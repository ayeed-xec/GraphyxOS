// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

struct Point: Hashable, Codable {
    var x: Int
    var y: Double
}

enum Shape: Equatable {
    case empty
    case circle(radius: Double)
    indirect case pair(Shape, Shape)
}

enum Failure: Error, Equatable {
    case code(Int)
    case text(String)
}

protocol Named {
    var name: String { get }
}

extension Named {
    var greeting: String { "hello \(name)" }
}

class Animal: Named {
    var name: String
    init(_ name: String) { self.name = name }
    func sound() -> String { "..." }
    static var ended = 0
    deinit { Animal.ended += 1 }
}

final class Dog: Animal {
    override func sound() -> String { "woof" }
}

struct Stack<Element> {
    private var items: [Element] = []
    mutating func push(_ item: Element) { items.append(item) }
    mutating func pop() -> Element? { items.popLast() }
    var count: Int { items.count }
}

extension Stack where Element: Numeric {
    func describe() -> String { "numeric of \(Element.self)" }
}

func largest<T: Comparable>(_ values: [T]) -> T? {
    values.reduce(nil) { best, next in best.map { max($0, next) } ?? next }
}

func fail(_ code: Int) throws(Failure) -> Int {
    if code > 0 { throw .code(code) }
    return code
}

func strings() {
    let flag = "\u{1F1EE}\u{1F1F3}"
    let family = "\u{1F468}\u{200D}\u{1F469}\u{200D}\u{1F467}"
    let composed = "caf\u{E9}"
    let decomposed = "cafe\u{301}"
    print("string equal=\(composed == decomposed) hash=\(composed.hashValue == decomposed.hashValue)")
    print("string counts=\(composed.count),\(decomposed.count) utf8=\(composed.utf8.count),\(decomposed.utf8.count)")
    print("string flag=\(flag.count) scalars=\(flag.unicodeScalars.count) utf16=\(flag.utf16.count)")
    print("string family=\(family.count) scalars=\(family.unicodeScalars.count) utf8=\(family.utf8.count)")
    print("string upper=\("stra\u{DF}e \u{3C2}".uppercased()) lower=\("\u{130}STANBUL \u{3A3}".lowercased())")
    print("string order=\(["b", "a", "\u{E9}", "Z", "10", "9", ""].sorted())")
    print("string repaired=\(String(decoding: [0x61, 0xFF, 0xE2, 0x82, 0x62], as: UTF8.self).unicodeScalars.map { $0.value })")
    print("string split=\("a,b,,c".split(separator: ",")) prefix=\("swift".prefix(3)) reversed=\(String("abc\(flag)".reversed()))")
    print("string debug=\("tab\t nul\0 quote\" \u{7}".debugDescription)")
    print("string hangul=\("\u{1112}\u{1161}\u{11AB}" == "\u{D55C}") indic=\("\u{915}\u{94D}\u{937}".count)")
    let words = (0..<40).map(String.init).joined(separator: " ")
    print("string long=\(words.count) contains=\(words.contains("39")) first=\(words.firstIndex(of: "9")!.utf16Offset(in: words))")
}

func numbers() {
    print("number double=\(0.1 + 0.2) \(1e16) \(1e15) \(Double.leastNonzeroMagnitude) \(Double.greatestFiniteMagnitude) \(-0.0) \(Double.nan) \(-Double.infinity)")
    print("number float=\(Float(0.1)) \(Float(16777216)) \(Float.leastNonzeroMagnitude)")
    print("number wrap=\(Int8.max &+ 1) overflow=\(Int8.max.addingReportingOverflow(1)) clamp=\(UInt8(clamping: 300))")
    print("number exactly=\(String(describing: Int(exactly: 2.5))) truncating=\(UInt8(truncatingIfNeeded: 511))")
    print("number radix=\(String(255, radix: 16)) \(String(-255, radix: 2)) \(Int("7f", radix: 16)!) parse=\(String(describing: Int("12x")))")
    print("number parse=\(Double("0x1.8p1")!) \(Double("1e400")!) \(String(describing: Double(" 1")))")
    print("number wide=\(Int64.min.magnitude.multipliedFullWidth(by: 3)) wide128=\(Int128.max)")
    print("number remainder=\((-7) % 3) \((-7).quotientAndRemainder(dividingBy: 3)) fp=\((-7.5).truncatingRemainder(dividingBy: 2)) rounded=\(2.5.rounded()) \(2.5.rounded(.toNearestOrEven))")
    print("number bits=\(40.trailingZeroBitCount) \(UInt32(1).leadingZeroBitCount) \(255.nonzeroBitCount) \(UInt32(1).byteSwapped)")
}

func collections() {
    var ages = ["ann": 3, "bob": 5]
    ages["cat", default: 0] += 7
    ages["bob"] = nil
    print("dictionary sorted=\(ages.sorted { $0.key < $1.key }) missing=\(String(describing: ages["bob"]))")
    print("dictionary grouped=\(Dictionary(grouping: 1...6) { $0 % 3 }.sorted { $0.key < $1.key })")
    let one = [Point(x: 1, y: 2.5): "p"]
    print("dictionary one=\(one) empty=\([String: Int]()) hash=\(one[Point(x: 1, y: 2.5)]!)")
    print("set sorted=\(Set([3, 1, 2, 3]).intersection([1, 3, 9]).sorted()) subset=\(Set([1]).isSubset(of: [1, 2]))")
    var array = Array(0..<10)
    array.removeSubrange(2..<5)
    array.insert(contentsOf: [90, 91], at: 1)
    let copy = array
    array.sort(by: >)
    print("array changed=\(array) copy=\(copy) slice=\(array[2...4]) lazy=\(Array((1...).lazy.map { $0 * $0 }.filter { $0 % 2 == 1 }.prefix(3)))")
    print("array print=\([Optional(1), nil]) nested=\([[1], []]) strings=\(["a\n"]) tuple=\((1, b: "x"))")
}

func casts() {
    let values: [Any] = [1, 2.5, "s", Point(x: 1, y: 2), Dog("rex"), [1, 2], ["k": 1], Optional<Int>.none as Any, Shape.empty, Int.self]
    for value in values {
        print("cast type=\(type(of: value)) int=\(value is Int) string=\(value is String) named=\((value as? any Named)?.greeting ?? "-") hashable=\(value is any Hashable) array=\(value is [Int])")
    }
    let animal: Animal = Dog("fido")
    print("cast dog=\((animal as? Dog)?.sound() ?? "-") any=\((animal as Any) as? Dog != nil) error=\((Failure.code(1) as any Error) as? Failure == .code(1))")
    print("cast nested=\((Optional(Optional(3)) as Any) as? Int ?? -1) dictionary=\((["a": 1] as [String: Any]) as? [String: Int] ?? [:])")
}

func mirrors() {
    let values: [Any] = [Point(x: 1, y: 2), Shape.pair(.empty, .circle(radius: 1)), [1, 2], ["a": 1], Dog("sam"), (1, x: "t"), Optional(1) as Any]
    for value in values {
        let mirror = Mirror(reflecting: value)
        let children = mirror.children.map { "\($0.label ?? "nil")=\($0.value is Animal ? "object" : "\($0.value)")" }
        print("mirror type=\(mirror.subjectType) style=\(String(describing: mirror.displayStyle)) children=\(children) super=\(mirror.superclassMirror.map { "\($0.subjectType)" } ?? "nil")")
    }
    var text = ""
    dump(Point(x: 3, y: 4), to: &text)
    dump(["k": Shape.circle(radius: 2)], to: &text)
    print("mirror dump=\(text.debugDescription)")
    print("mirror keypath=\(Point(x: 9, y: 0)[keyPath: \Point.x]) name=\(String(reflecting: Point.self)) generic=\(Stack<[Int?]>.self)")
}

print("version stdlib=\(_SwiftStdlibVersion.current)")
strings()
numbers()
collections()
casts()
mirrors()

var stack = Stack<Int>()
stack.push(1)
stack.push(2)
print("generic pop=\(stack.pop() ?? -1) count=\(stack.count) describe=\(stack.describe()) largest=\(largest(["b", "c", "a"]) ?? "-")")
do {
    _ = try fail(0)
    _ = try fail(7)
} catch {
    print("error typed=\(error) any=\(error as any Error) optional=\(String(describing: try? fail(3)))")
}
do {
    struct Local: Error { var why = "because" }
    defer { print("error defer") }
    throw Local()
} catch let error {
    print("error caught=\(error) type=\(type(of: error))")
}
weak var gone: Animal?
do {
    let cat = Animal("tom")
    gone = cat
    withExtendedLifetime(cat) {
        print("class name=\(gone?.name ?? "-") greeting=\(cat.greeting) sound=\(cat.sound())")
    }
}
print("class gone=\(gone == nil) deinit=\(Animal.ended)")
