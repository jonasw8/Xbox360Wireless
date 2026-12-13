"""Exercita a gravação em um diretório temporário. Não consulta os processos reais."""
import os
from pathlib import Path
import runpy
import shutil
import sys
import tempfile
from unittest.mock import patch
import subprocess
from xml.etree.ElementTree import ParseError

folder = Path(__file__).resolve().parent.parent / 'Life-is-Strange'
with tempfile.TemporaryDirectory() as tmp, patch.dict(os.environ, {'HOME': ''}):
    home = Path(tmp).resolve()
    os.environ['HOME'] = str(home)
    tool = runpy.run_path(str(folder / 'Selecionar-02FD.command'))
    prefs, backup, profile = (tool[k] for k in ('PREFS', 'BACKUP', 'FILE'))
    assert home in prefs.parents and home in backup.parents and home in profile.parents
    profile.parent.mkdir(parents=True)
    shutil.copy(folder / profile.name, profile)
    if len(sys.argv) > 1:
        original = Path(sys.argv[1]).read_bytes()
    else:
        selection = b'<value name="SelectedConfigurationName" type="string">kCGPManual-RetrieveLocalised</value>'
        original = (b'<registry><key name="GamePadConfiguration"><key name="Xbox 360 Wireless Controller [Microsoft]">\n'
                    + selection + b'</key><key name="Other">' + selection + b'</key></key></registry>')
    prefs.write_bytes(original)
    activated = original.replace(tool['MANUAL'].encode(), tool['PROFILE'].encode(), 1)
    def run(action, reject=False, code=1):
        result = subprocess.CompletedProcess([], code, b'', b'')
        previous = prefs.read_bytes()
        with patch.object(sys, 'argv', ['test', action]), patch('subprocess.run', return_value=result):
            try:
                tool['run']()
            except (ValueError, ParseError) as error:
                assert reject and prefs.read_bytes() == previous, error
            else:
                assert not reject
    run('status')
    assert not backup.exists() and prefs.read_bytes() == original
    run('ativar', True, 0)
    run('ativar', True, 2)
    old_profile = profile.read_bytes()
    profile.write_bytes(b'changed')
    run('ativar', True)
    profile.write_bytes(old_profile)
    assert not backup.exists()
    run('ativar')
    assert backup.read_bytes() == original and prefs.read_bytes() == activated
    run('ativar')
    prefs.write_bytes(activated + b'\n')
    run('restaurar')
    assert prefs.read_bytes() == original + b'\n' and backup.read_bytes() == original
    prefs.write_bytes(original.replace(tool['MANUAL'].encode(), b'Some other choice'))
    run('ativar', True)
    prefs.write_bytes(original[:-40])
    run('ativar', True)
    prefs.unlink()
    prefs.symlink_to(backup)
    run('ativar', True)
    assert backup.read_bytes() == original
    print('Feral profile PASS')
