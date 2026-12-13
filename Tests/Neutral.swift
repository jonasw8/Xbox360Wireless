func feed(_ bytes: [UInt8], _ summary: inout NeutralSummary) {
    bytes.withUnsafeBufferPointer { summary.add($0) }
}

let neutral: [UInt8] = [0,128,0,128,0,128,0,128,0,0,0,0,0,0,0,0]
var s = NeutralSummary()
precondition(!s.show("empty"))
feed(neutral, &s)
feed([1] + neutral, &s)
for axis in s.axes { precondition(axis.low == 32768 && axis.high == 32768 && axis.outside == 0) }
precondition(s.samples == 2 && s.rejected == 0 && s.buttons == 0 && s.hat == 0 && s.show("center"))
for bad in [[UInt8](), Array(neutral.dropFirst()), [2] + neutral, [1,1] + neutral] {
    feed(bad, &s)
}
for index in [9,11,12] {
    var bad = neutral
    bad[index] = index == 12 ? 9 : 4
    feed(bad, &s)
}
precondition(s.samples == 2 && s.rejected == 7 && !s.show("invalid frames"))
s = NeutralSummary()
let active: [UInt8] = [0,0,255,255,0,112,0,144,255,3,2,1,8,0,0,1]
feed(active, &s)
precondition(s.samples == 1 && s.buttons == 1 && s.hat == 1)
precondition(s.maxLT == 1023 && s.maxRT == 258 && s.axes.map(\.outside) == [1,1,0,1] && s.show("active"))
for index in [0,1,3,4,6,7,11,12,13,14,16] {
    var pressed = neutral
    pressed[13 + index/8] = 1 << (index%8)
    let old = s.buttons
    feed([1] + pressed, &s)
    precondition(s.buttons == old+1)
}
for index in [2,5,8,9,10,15,17,18,19,20,21,22,23] {
    var padding = neutral
    padding[13 + index/8] = 1 << (index%8)
    let old = s.buttons
    feed(padding, &s)
    precondition(s.buttons == old)
}
s = NeutralSummary()
for lx in [28671,28672,32768,36863,36864,36865] {
    var report = neutral
    report[0] = UInt8(lx & 255)
    report[1] = UInt8(lx >> 8)
    feed(report, &s)
}
precondition(s.samples == 6 && s.axes[0].outside == 3 && s.show("threshold"))
print("NeutralSummary PASS")
