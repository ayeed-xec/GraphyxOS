// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

import Foundation

@objc protocol Speaker {
    func speak(_ word: String) -> String
    @objc optional func whisper() -> String
}

@objc(ProbeCounter) class Counter: NSObject, Speaker {
    @objc dynamic var value = 0
    @objc func add(_ amount: Int) -> Int {
        value += amount
        return value
    }
    func speak(_ word: String) -> String { "said \(word)" }
    override var description: String { "Counter(\(value))" }
}

class Plain {
    var x = 1
}

struct Opaque: Error, Equatable {
    var n = 4
}

func name(_ object: AnyObject) -> String { NSStringFromClass(object_getClass(object)!) }

let long = String(repeating: "long string ", count: 4)
for text in ["", "short", long, "caf\u{E9} \u{1F1EE}\u{1F1F3}"] {
    let bridged = text as NSString
    print("string class=\(name(bridged)) length=\(bridged.length) back=\(bridged as String == text) hash=\(bridged.hash == NSString(string: text).hash) equal=\(bridged.isEqual(to: text))")
}
let foreign = NSMutableString(string: "mutable")
let copied = foreign as String
foreign.append("!")
print("string copied=\(copied) native=\(foreign as String) index=\((foreign as String).utf16.count)")

let array = [1, 2, 3] as NSArray
let objects = [Counter(), Counter()] as NSArray
print("array class=\(name(array)) objects=\(name(objects)) count=\(array.count) back=\(array as? [Int] ?? []) wrong=\(array as? [String] == nil)")
let dictionary = ["a": 1] as NSDictionary
print("dictionary class=\(name(dictionary)) value=\(dictionary["a"] ?? "nil") back=\(dictionary as? [String: Int] ?? [:])")
let set = Set([1, 2]) as NSSet
print("set class=\(name(set)) contains=\(set.contains(2)) back=\((set as? Set<Int>)?.count ?? -1)")
for value in [1, 2.5, true, UInt8(7)] as [Any] {
    let boxed = value as AnyObject
    print("box swift=\(type(of: value)) object=\(type(of: boxed)) int=\(boxed as? Int as Any) double=\(boxed as? Double as Any) bool=\(boxed as? Bool as Any)")
}
let box = Opaque() as AnyObject
print("box opaque=\(name(box)) back=\(box as? Opaque == Opaque()) null=\(name(Optional<Int>.none as AnyObject))")

let counter = Counter()
let selector = NSSelectorFromString("add:")
print("class name=\(NSStringFromClass(Counter.self)) super=\(NSStringFromClass(Counter.superclass()!)) responds=\(counter.responds(to: selector)) lookup=\(NSClassFromString("ProbeCounter") == Counter.self)")
print("class kvc=\(counter.add(5)),\(counter.value(forKey: "value") ?? "nil") description=\(counter) hash=\(counter.hash == counter.hashValue)")
let speaker: any Speaker = counter
print("protocol speak=\(speaker.speak("hi")) whisper=\(speaker.whisper?() ?? "none") conforms=\(counter.conforms(to: Speaker.self))")
var changes: [String] = []
let observation = counter.observe(\.value, options: [.old, .new]) { _, change in
    changes.append("\(change.oldValue ?? -1)>\(change.newValue ?? -1)")
}
_ = counter.add(1)
observation.invalidate()
_ = counter.add(1)
print("class observed=\(changes)")
let plain = Plain()
print("class plain=\(NSStringFromClass(Plain.self).split(separator: ".").last ?? "") root=\(class_getSuperclass(Plain.self).map { NSStringFromClass($0) } ?? "nil") responds=\((plain as AnyObject).responds(to: NSSelectorFromString("retain")))")

let error = Opaque() as NSError
print("error domain=\(error.domain.split(separator: ".").last ?? "") code=\(error.code) back=\((error as any Error) as? Opaque == Opaque())")
let cocoa = NSError(domain: "D", code: 9, userInfo: [NSLocalizedDescriptionKey: "told"])
print("error class=\(name(error)) localized=\((cocoa as any Error).localizedDescription) nserror=\((cocoa as any Error) as NSError === cocoa)")
do {
    _ = try FileManager.default.attributesOfItem(atPath: "/nonexistent")
} catch let problem as CocoaError {
    print("error cocoa=\(problem.code == .fileReadNoSuchFile)")
}
autoreleasepool {
    weak var weakly: NSObject?
    autoreleasepool {
        let object = Counter()
        weakly = object
        withExtendedLifetime(object) { print("weak alive=\(weakly != nil)") }
    }
    print("weak gone=\(weakly == nil)")
}
let block: @convention(block) (Int) -> Int = { $0 + 1 }
print("block class=\(name(block as AnyObject).hasSuffix("Block__")) called=\(block(1))")
