// Observe only the test geometry, without changing displays or reading pixels.
import Foundation
import CoreGraphics

let samples = max(1,min(480,Int(CommandLine.arguments.dropFirst().first ?? "1") ?? 1))
for i in 0..<samples {
    var ids=[CGDirectDisplayID](repeating:0,count:32)
    var count:UInt32=0
    var candidates=[String]()
    let result=CGGetOnlineDisplayList(UInt32(ids.count),&ids,&count)
    for id in ids.prefix(Int(count)) {
        guard let m=CGDisplayCopyDisplayMode(id),
              (m.pixelWidth==768 && m.pixelHeight==784) || (m.width==768 && m.height==784) else { continue }
        let modes=CGDisplayCopyAllDisplayModes(id,nil) as? [CGDisplayMode] ?? []
        let rates=Set(modes.filter{$0.pixelWidth==m.pixelWidth && $0.pixelHeight==m.pixelHeight}.map{$0.refreshRate}).sorted()
        candidates.append("current=\(m.refreshRate) modes=\(rates)")
    }
    let line="\(Int(Date().timeIntervalSince1970*1000)) status=\(result.rawValue) matches=\(candidates.count) \(candidates.joined(separator:" "))\n"
    FileHandle.standardOutput.write(Data(line.utf8))
    if i+1<samples {Thread.sleep(forTimeInterval:0.5)}
}
