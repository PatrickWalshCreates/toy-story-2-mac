// SPDX-License-Identifier: GPL-3.0-or-later
import AppKit
import SwiftUI

/// The game. (A list of one: the building and running below came from a launcher for two.)
struct Title: Identifiable, Equatable {
    let id: String, name: String, short: String, line: String
    /// The player folder is the game's own (saves, settings and log), named by the program itself.
    var folder: URL { Library.home.appendingPathComponent(name) }
    var app: URL { Library.games.appendingPathComponent(name + ".app") }
    var program: URL { app.appendingPathComponent("Contents/MacOS/" + id) }
    var picture: URL { Library.games.appendingPathComponent(id + ".bmp") }
    static let all = [Title(id: "toy2", name: "Toy Story 2", short: "Toy Story 2", line: "The 1999 original")]
}

/// Which games are built, and the launcher's two jobs: building one and running one.
@MainActor final class Library: ObservableObject {
    enum Activity: Equatable { case idle, needsTools, building(String?), playing(String) }
    @Published var activity = Activity.idle { didSet { trace("\(activity)") } }
    @Published var progress = 0.0
    @Published var step = ""
    @Published var problem: String? { didSet { if let problem { trace("problem: \(problem)") } } }
    @Published private(set) var built: Set<String> = []
    @Published private(set) var outdated: Set<String> = []
    @Published private(set) var pictures: [String: NSImage] = [:]
    private var worker: Process?, waiting: (URL, String?)?, buildLog = "", cancelled = false

    nonisolated static let home = FileManager.default.urls(for: .applicationSupportDirectory, in: .userDomainMask)[0]
    nonisolated static let support = home.appendingPathComponent("Buzz Lightyear to the Rescue")
    nonisolated static let games = support.appendingPathComponent("Games"), logs = support.appendingPathComponent("logs")
    private var resources: URL { Bundle.main.resourceURL! }
    private let files = FileManager.default

    /// For Launcher/test.sh.
    private func trace(_ text: String) {
        if ProcessInfo.processInfo.environment["TOY2_TRACE"] != nil { FileHandle.standardError.write(Data("[launcher] \(text)\n".utf8)) }
    }

    init() { refresh() }

    func refresh() {
        let current = (try? Data(contentsOf: resources.appendingPathComponent("port/discs.json")))
            .flatMap { (try? JSONSerialization.jsonObject(with: $0) as? [String: Any])?["build"] as? String }
        built = Set(Title.all.filter { files.isExecutableFile(atPath: $0.program.path) }.map(\.id))
        outdated = Set(Title.all.filter { title in
            let was = try? String(contentsOf: title.app.appendingPathComponent("Contents/Resources/build.txt"), encoding: .utf8)
            return built.contains(title.id) && was?.trimmingCharacters(in: .whitespacesAndNewlines) != current
        }.map(\.id))
        for title in Title.all { pictures[title.id] = NSImage(contentsOf: title.picture) }
    }

    /// For the pictures of the window that Launcher/README and tests take.
    func pretend(built ids: Set<String>, pictures art: [String: NSImage]) { built = ids; outdated = []; pictures = art }

    var busy: Bool { if case .idle = activity { false } else { true } }
    func isBuilding(_ title: Title) -> Bool { if case .building(let id) = activity { id == title.id } else { false } }
    func isPlaying(_ title: Title) -> Bool { activity == .playing(title.id) }

    // MARK: Building

    nonisolated static func toolsInstalled() -> Bool {
        func succeeds(_ tool: String, _ arguments: [String]) -> Bool {
            let p = Process()
            p.executableURL = URL(fileURLWithPath: tool); p.arguments = arguments
            p.standardOutput = FileHandle.nullDevice; p.standardError = FileHandle.nullDevice
            guard (try? p.run()) != nil else { return false }
            p.waitUntilExit()
            return p.terminationStatus == 0
        }
        // xcode-select first: the others put up Apple's install dialog when nothing is there.
        return succeeds("/usr/bin/xcode-select", ["-p"]) && succeeds("/usr/bin/xcrun", ["-f", "clang"])
            && succeeds("/usr/bin/python3", ["-c", ""])
    }

    /// The disc itself says which game it is; `only` insists on one.
    func build(from disc: URL, only: String? = nil) {
        guard !busy || activity == .needsTools else { return }
        problem = nil
        if let open = Title.all.first(where: { running($0) != nil && (only == nil || only == $0.id) }) {
            problem = "Quit \(open.short) first, then build it again."; return
        }
        let forced = ProcessInfo.processInfo.environment["TOY2_TEST_NO_TOOLS"] != nil
        activity = .building(only)
        progress = 0; step = "Reading the disc image"
        Task {
            if await Task.detached(operation: { !forced && Self.toolsInstalled() }).value { start(disc, only) }
            else { waiting = (disc, only); activity = .needsTools }
        }
    }

    func installTools() {
        let p = Process()
        p.executableURL = URL(fileURLWithPath: "/usr/bin/xcode-select"); p.arguments = ["--install"]
        try? p.run()
        Task {
            while activity == .needsTools {
                try? await Task.sleep(for: .seconds(4))
                if await Task.detached(operation: { Self.toolsInstalled() }).value, activity == .needsTools, let (disc, only) = waiting {
                    start(disc, only)
                }
            }
        }
    }

    private func start(_ disc: URL, _ only: String?) {
        let p = Process(), pipe = Pipe()
        p.executableURL = URL(fileURLWithPath: "/usr/bin/python3")
        p.arguments = ["-E", "-s", "-B", resources.appendingPathComponent("build_game.py").path, resources.path, disc.path,
                       Self.support.appendingPathComponent("Build").path, Self.games.path] + (only.map { [$0] } ?? [])
        p.standardOutput = pipe; p.standardError = pipe
        buildLog = ""; cancelled = false; progress = 0; step = "Reading the disc image"; activity = .building(only); worker = p
        let lines = Lines()
        pipe.fileHandleForReading.readabilityHandler = { handle in
            let data = handle.availableData
            if data.isEmpty { handle.readabilityHandler = nil; return }
            guard let text = lines.add(data) else { return }
            Task { @MainActor in text.split(separator: "\n").forEach { self.read(String($0)) } }
        }
        p.terminationHandler = { done in
            let ok = done.terminationStatus == 0 && done.terminationReason == .exit
            Task { @MainActor in
                try? await Task.sleep(for: .milliseconds(300)) // let the last lines arrive
                self.finished(ok)
            }
        }
        do { try p.run() } catch { problem = "The build couldn’t start: \(error.localizedDescription)"; activity = .idle }
    }

    private func read(_ line: String) {
        buildLog += line + "\n"
        let parts = line.split(separator: " ", maxSplits: 2).map(String.init)
        if line.hasPrefix("P "), parts.count == 3, let percent = Double(parts[1]) {
            withAnimation(.easeOut(duration: 0.4)) { progress = percent / 100 }
            step = parts[2]
        } else if line.hasPrefix("G "), !cancelled { activity = .building(parts[1]) }
        else if line.hasPrefix("T "), let title = Title.all.first(where: { $0.id == parts[1] }) { pictures[title.id] = NSImage(contentsOf: title.picture) }
        else if line.hasPrefix("E ") { problem = String(line.dropFirst(2)) }
    }

    private func finished(_ ok: Bool) {
        worker = nil
        try? files.createDirectory(at: Self.logs, withIntermediateDirectories: true)
        try? buildLog.write(to: Self.logs.appendingPathComponent("build.log"), atomically: true, encoding: .utf8)
        if cancelled { problem = nil } else if !ok, problem == nil { problem = "The build stopped unexpectedly." }
        activity = .idle
        refresh()
        if ok { trace("ready") }
    }

    func cancel() {
        if activity == .needsTools { waiting = nil; activity = .idle; return }
        cancelled = true; worker?.terminate()
    }

    func remove(_ title: Title) {
        do { try files.trashItem(at: title.app, resultingItemURL: nil) } catch { problem = error.localizedDescription }
        refresh()
    }

    // MARK: Playing

    func play(_ title: Title, _ settings: Settings) {
        guard !busy, built.contains(title.id) else { return }
        problem = nil
        if let open = running(title) { open.activate(); NSApp.terminate(nil); return }
        let p = Process()
        p.executableURL = title.program
        var environment = ProcessInfo.processInfo.environment
        environment.merge(settings.environment) { $1 }
        environment["TOY2_LAUNCHER"] = Bundle.main.executablePath // reopened with --crashed (runtime/start.c)
        environment["TOY2_GAME"] = title.id
        p.environment = environment
        p.standardInput = FileHandle.nullDevice; p.standardOutput = FileHandle.nullDevice; p.standardError = FileHandle.nullDevice
        let began = Date()
        p.terminationHandler = { done in
            let failed = done.terminationReason == .uncaughtSignal || done.terminationStatus == 2 // 2: could not set up
            Task { @MainActor in self.stopped(title, failed, began) }
        }
        do { try p.run() } catch { problem = "The game couldn’t start: \(error.localizedDescription)"; return }
        worker = p; activity = .playing(title.id)
        NSApp.yieldActivation(toApplicationWithBundleIdentifier: "toystory2mac." + title.id)
        NSApp.hide(nil)
        // From here on the game looks after itself. The wait is for one that can't even start.
        Task { try? await Task.sleep(for: .seconds(3)); if isPlaying(title) { leave() } }
    }

    private func leave() { trace("closed"); NSApp.terminate(nil) }

    private func stopped(_ title: Title, _ failed: Bool, _ began: Date) {
        worker = nil
        guard failed else { leave(); return }
        activity = .idle
        NSApp.unhide(nil); NSApp.activate()
        explainCrash(title.id, since: began)
    }

    /// This player's game, if it is open. The launcher closes when a game starts, but can be opened again.
    private func running(_ title: Title) -> NSRunningApplication? {
        NSRunningApplication.runningApplications(withBundleIdentifier: "toystory2mac." + title.id)
            .first { $0.bundleURL?.resolvingSymlinksInPath().path == title.app.resolvingSymlinksInPath().path }
    }

    func explainCrash(_ id: String?, since began: Date = .distantPast) {
        guard let title = Title.all.first(where: { $0.id == id }) else { problem = "The game stopped unexpectedly."; return }
        // The next start replaces game.log, so keep this one.
        let log = title.folder.appendingPathComponent("logs/game.log"), kept = title.folder.appendingPathComponent("logs/last-crash.log")
        var reason: String?
        if let written = (try? log.resourceValues(forKeys: [.contentModificationDateKey]))?.contentModificationDate, written >= began,
           let data = try? Data(contentsOf: log) {
            try? data.write(to: kept)
            reason = String(decoding: data, as: UTF8.self).split(separator: "\n").last { $0.contains("fatal: ") }?
                .components(separatedBy: "fatal: ").last
        }
        problem = "\(title.short) stopped unexpectedly. Anything since your last save may be lost."
            + (reason.map { "\n\($0.prefix(200))" } ?? "")
    }

    func showLogs() { reveal(Self.logs) }
    func showFolder(_ title: Title) { reveal(title.folder) }
    private func reveal(_ folder: URL) {
        try? files.createDirectory(at: folder, withIntermediateDirectories: true)
        NSWorkspace.shared.open(folder)
    }
}

/// Collects output until a line is complete. Only the pipe's own queue uses it.
private final class Lines: @unchecked Sendable {
    private var pending = Data()
    func add(_ data: Data) -> String? {
        pending.append(data)
        guard let end = pending.lastIndex(of: 10) else { return nil }
        let text = String(decoding: pending[..<end], as: UTF8.self)
        pending.removeSubrange(...end)
        return text
    }
}

@MainActor final class Settings: ObservableObject {
    @AppStorage("screen") var screen = "1280x720"
    @AppStorage("sound") var sound = true

    static var screens: [(String, String)] {
        let room = NSScreen.main?.visibleFrame.size ?? CGSize(width: 1440, height: 900)
        return [(960, 540), (1280, 720), (1600, 900), (1920, 1080), (960, 720), (1280, 960)]
            .filter { CGFloat($0.0) <= room.width && CGFloat($0.1) <= room.height }
            .map { ("\($0.0)x\($0.1)", "\($0.0) × \($0.1) window") } + [("full", "Full screen")]
    }
    var environment: [String: String] {
        ["NFSPC_FULLSCREEN": screen == "full" ? "1" : "0", "NFSPC_WINDOW_SIZE": screen == "full" ? "1280x720" : screen,
         "NFSPC_MUTE": sound ? "0" : "1"]
    }
}
