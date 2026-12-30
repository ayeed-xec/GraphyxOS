// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

import Dispatch

actor Account {
    private var balance = 0
    func deposit(_ amount: Int) { balance += amount }
    func total() -> Int { balance }
    func reenter(_ other: Account) async -> Int {
        balance = 1
        await other.visit(self)
        return balance
    }
    func visit(_ caller: Account) async { await caller.deposit(1) }
}

@globalActor actor Worker {
    static let shared = Worker()
}

@Worker final class Tally {
    static let shared = Tally()
    private var count = 0
    func bump() -> Int {
        count += 1
        return count
    }
}

enum Local {
    @TaskLocal static var name = "default"
}

struct Stop: Error {}

func fibonacci(_ n: Int) async -> Int {
    if n < 2 { return n }
    async let a = fibonacci(n - 1)
    async let b = fibonacci(n - 2)
    return await a + b
}

@MainActor func onMain() -> Bool {
    dispatchPrecondition(condition: .onQueue(.main))
    return true
}

print("async let=\(await fibonacci(10))")

let account = Account()
await withTaskGroup(of: Void.self) { group in
    for _ in 0..<1000 { group.addTask { await account.deposit(1) } }
}
print("actor total=\(await account.total()) reenter=\(await Account().reenter(Account()))")

let squares = await withTaskGroup(of: Int.self) { group in
    for i in 1...10 { group.addTask { i * i } }
    return await group.reduce(0, +)
}
print("group sum=\(squares)")
do {
    try await withThrowingTaskGroup(of: Int.self) { group in
        group.addTask { throw Stop() }
        group.addTask {
            try await Task.sleep(for: .seconds(20))
            return 1
        }
        for try await _ in group {}
    }
} catch {
    print("group error=\(error)")
}

let sleeper = Task {
    do {
        try await Task.sleep(for: .seconds(20))
        return "slept"
    } catch {
        return "\(type(of: error)) cancelled=\(Task.isCancelled)"
    }
}
sleeper.cancel()
print("cancel result=\(await sleeper.value)")
let handled = Task {
    await withTaskCancellationHandler {
        await withCheckedContinuation { continuation in
            DispatchQueue.global().async { continuation.resume(returning: "resumed") }
        }
    } onCancel: {}
}
print("continuation result=\(await handled.value)")

for priority in [TaskPriority.background, .utility, .medium, .userInitiated] {
    let seen = await Task.detached(priority: priority) { Task.currentPriority.rawValue }.value
    print("priority asked=\(priority.rawValue) at-least=\(seen >= priority.rawValue)")
}

await Local.$name.withValue("bound") {
    async let child = Local.name
    let detached = await Task.detached { Local.name }.value
    print("local child=\(await child) detached=\(detached)")
}
print("local after=\(Local.name)")

let (stream, feed) = AsyncStream.makeStream(of: Int.self, bufferingPolicy: .bufferingNewest(3))
for i in 0..<5 { feed.yield(i) }
feed.finish()
var received: [Int] = []
for await item in stream { received.append(item) }
print("stream received=\(received)")

print("main actor=\(onMain()) global=\(await Tally.shared.bump()),\(await Tally.shared.bump())")
let clock = ContinuousClock()
let started = clock.now
try await Task.sleep(for: .milliseconds(20))
print("clock slept=\(clock.now - started >= .milliseconds(20)) unit=\(Duration.milliseconds(1500))")
await Task.yield()
print("done")
