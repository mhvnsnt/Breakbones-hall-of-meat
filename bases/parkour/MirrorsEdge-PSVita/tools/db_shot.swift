import CoreGraphics
import Foundation
let pid=Int32(CommandLine.arguments[1])!
let wins=CGWindowListCopyWindowInfo([.optionOnScreenOnly],0) as! [[String:Any]]
for w in wins where (w[kCGWindowOwnerPID as String] as? Int32)==pid && (w[kCGWindowLayer as String] as? Int)==0 { print(w[kCGWindowNumber as String]!) }
