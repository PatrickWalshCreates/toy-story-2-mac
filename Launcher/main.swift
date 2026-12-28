// SPDX-License-Identifier: GPL-3.0-or-later
import AppKit
import SwiftUI
import UniformTypeIdentifiers

/// Plain observable state: SwiftUI's @State needs Xcode, and this builds with the Command Line Tools.
@MainActor final class ViewState: ObservableObject {
    @Published var dropping = false
    @Published var showingControls = false
    @Published var removing: Title?
}

let windowSize = CGSize(width: 720, height: 610)

struct LauncherView: View {
    @ObservedObject var library: Library
    @ObservedObject var settings: Settings
    @ObservedObject var view: ViewState

    var body: some View {
        VStack(spacing: 0) {
            poster.frame(width: windowSize.width, height: 440).clipped()
            VStack(spacing: 16) { GameControls(title: Title.all[0], library: library, settings: settings, view: view).frame(height: 62); footer }
                .padding(.horizontal, 24).frame(maxHeight: .infinity)
        }
        .frame(width: windowSize.width, height: windowSize.height)
        .background(Palette.night)
        .overlay(alignment: .top) { notice }
        .overlay {
            if view.dropping && !library.busy {
                RoundedRectangle(cornerRadius: 8).strokeBorder(Palette.orange, lineWidth: 5).allowsHitTesting(false)
            }
        }
        .preferredColorScheme(.dark).tint(Palette.orange)
        .onDrop(of: [.fileURL], isTargeted: $view.dropping) { items in
            guard !library.busy, let item = items.first else { return false }
            _ = item.loadObject(ofClass: URL.self) { url, _ in
                if let url { Task { @MainActor in library.build(from: url) } }
            }
            return true
        }
        .sheet(isPresented: $view.showingControls) { Controls() }
        .confirmationDialog("Move \(view.removing?.short ?? "the game") to the Trash?",
                            isPresented: Binding(get: { view.removing != nil }, set: { if !$0 { view.removing = nil } })) {
            Button("Move to Trash", role: .destructive) { if let title = view.removing { library.remove(title) } }
        } message: { Text("Your saves are kept. You can build the game again from your disc image.") }
    }

    @ViewBuilder private var poster: some View {
        // From the player's own disc; until then the launcher's own drawing.
        if let picture = library.pictures[Title.all[0].id] {
            Image(nsImage: picture).resizable().interpolation(.high).scaledToFill().accessibilityLabel(Title.all[0].name)
        } else { Poster().accessibilityLabel(Title.all[0].name) }
    }

    private var footer: some View {
        HStack(spacing: 14) {
            Picker("Display", selection: $settings.screen) {
                ForEach(Settings.screens, id: \.0) { Text($0.1).tag($0.0) }
            }.frame(width: 235)
            Toggle("Sound", isOn: $settings.sound).toggleStyle(.switch).tint(Palette.orange)
            Spacer()
            Button("Controls…") { view.showingControls = true }
        }.controlSize(.large).disabled(library.busy)
    }

    @ViewBuilder private var notice: some View {
        if let problem = library.problem {
            HStack(alignment: .firstTextBaseline, spacing: 10) {
                Image(systemName: "exclamationmark.triangle.fill").foregroundStyle(Palette.yellow).accessibilityHidden(true)
                Text(problem).fixedSize(horizontal: false, vertical: true).textSelection(.enabled)
                Spacer(minLength: 0)
                Button("Show Logs", action: library.showLogs)
                Button("Dismiss", systemImage: "xmark") { library.problem = nil }.labelStyle(.iconOnly)
            }
            .padding(12).background(RoundedRectangle(cornerRadius: 10, style: .continuous).fill(.black.opacity(0.88)))
            .overlay(RoundedRectangle(cornerRadius: 10, style: .continuous).strokeBorder(Palette.orange.opacity(0.7)))
            .padding(12)
        }
    }
}

struct GameControls: View {
    let title: Title
    @ObservedObject var library: Library
    @ObservedObject var settings: Settings
    @ObservedObject var view: ViewState

    @ViewBuilder var body: some View {
        if library.isBuilding(title) || library.activity == .building(nil) && title == Title.all[0] {
            HStack(spacing: 14) {
                VStack(alignment: .leading, spacing: 7) {
                    ProgressView(value: library.progress).tint(Palette.orange).accessibilityLabel(library.step)
                    HStack { Text(library.step); Spacer(); Text("\(Int(library.progress * 100))%").monospacedDigit() }
                        .font(.system(size: 13, weight: .medium)).foregroundStyle(.white.opacity(0.85))
                }
                Button("Cancel") { library.cancel() }.controlSize(.large)
            }
        } else if library.activity == .needsTools {
            if title == Title.all[0] {
                HStack(spacing: 14) {
                    Text("Building needs Apple’s free Command Line Tools. Install them, and the build starts by itself.").font(.system(size: 13)).foregroundStyle(.white)
                        .fixedSize(horizontal: false, vertical: true)
                    VStack { BigButton(text: "Get Tools", action: library.installTools).frame(width: 130); Button("Cancel") { library.cancel() } }
                }
            }
        } else if library.built.contains(title.id) {
            HStack(spacing: 12) {
                BigButton(text: library.isPlaying(title) ? "Playing" : "Play", icon: "play.fill") { library.play(title, settings) }
                if library.outdated.contains(title.id) { Button("Update…", action: choose).controlSize(.large).help("This launcher can build a newer version. Your saves are kept.") }
                Menu {
                    Button("Show Saves and Log") { library.showFolder(title) }
                    Divider()
                    Button("Build Again from Disc Image…", action: choose)
                    Button("Remove Built Game…") { view.removing = title }
                } label: { Image(systemName: "ellipsis").accessibilityLabel("More") }.menuIndicator(.hidden).controlSize(.large).fixedSize()
            }.disabled(library.busy)
        } else {
            HStack(spacing: 14) {
                Text("Choose an ISO image of your own disc, or drop it here.").font(.system(size: 13)).foregroundStyle(.white.opacity(0.85))
                    .fixedSize(horizontal: false, vertical: true)
                Spacer(minLength: 0)
                BigButton(text: "Choose Disc", action: choose).frame(width: 170)
            }.disabled(library.busy)
        }
    }

    private func choose() {
        let panel = NSOpenPanel()
        panel.message = "Choose an image of your \(title.short) disc"
        panel.prompt = "Build Game"
        panel.allowedContentTypes = ["iso", "cdr", "bin"].compactMap { UTType(filenameExtension: $0) }
        if panel.runModal() == .OK, let url = panel.url { library.build(from: url, only: title.id) }
    }
}

struct BigButton: View {
    let text: String
    var icon: String?
    let action: () -> Void
    @Environment(\.isEnabled) private var enabled
    var body: some View {
        Button(action: action) {
            HStack(spacing: 9) {
                if let icon { Image(systemName: icon).accessibilityHidden(true) }
                Text(text)
            }.font(.system(size: 19, weight: .heavy)).foregroundStyle(.black).frame(maxWidth: .infinity).frame(height: 46)
                .background(RoundedRectangle(cornerRadius: 9, style: .continuous)
                    .fill(LinearGradient(colors: [Palette.yellow, Palette.orange], startPoint: .top, endPoint: .bottom)))
                .opacity(enabled ? 1 : 0.5).contentShape(Rectangle())
        }.buttonStyle(.plain)
    }
}

struct Controls: View {
    @Environment(\.dismiss) private var dismiss
    private let rows = [("Buzz", [("Arrow keys", "Move"), ("Space", "Jump. Again in the air: jump higher"), ("Left Ctrl", "Laser. Hold it to charge"),
                                  ("Left Shift", "Spin attack. Hold it to charge"), ("Tab", "Look through the visor"), ("Q", "Lock on to a target"),
                                  ("Del, Pg Dn", "Turn the camera (Fn+⌫ and Fn+↓ on a MacBook)")]),
                        ("Anywhere", [("Return", "Pause"), ("Space, Esc", "In menus: choose, go back"), ("F1", "Picture, sound, controls and extras"), ("⌘Q", "Quit")])]
    var body: some View {
        VStack(alignment: .leading, spacing: 16) {
            Text("Controls").font(.title2.bold())
            ForEach(rows, id: \.0) { section in
                VStack(alignment: .leading, spacing: 7) {
                    Text(section.0).font(.headline).foregroundStyle(Palette.orange)
                    ForEach(section.1, id: \.1) { row in
                        HStack(alignment: .firstTextBaseline) {
                            Text(row.0).fontWeight(.semibold).frame(width: 96, alignment: .leading)
                            Text(row.1)
                        }
                    }
                }
            }
            Text("A gamepad works too, best with its left stick. The game’s own options can change the keys.").font(.callout).foregroundStyle(.secondary)
            HStack { Spacer(); Button("Done") { dismiss() }.keyboardShortcut(.defaultAction) }
        }.padding(24).frame(width: 470)
    }
}

@MainActor final class AppDelegate: NSObject, NSApplicationDelegate {
    static let shared = AppDelegate()
    var library: Library!
    func applicationShouldTerminateAfterLastWindowClosed(_ app: NSApplication) -> Bool { if case .playing = library.activity { false } else { true } }
    @objc func about(_ sender: Any?) {
        let text = "By PatrickWalshCreates. Built with the original NFS Classics for Apple Silicon project by Oleksandr Kostenko (sanyokkua), and guidance from a very helpful AI."
        let style = NSMutableParagraphStyle(); style.alignment = .center
        NSApp.orderFrontStandardAboutPanel(options: [.credits: NSAttributedString(string: text, attributes: [
            .font: NSFont.systemFont(ofSize: NSFont.smallSystemFontSize), .foregroundColor: NSColor.labelColor, .paragraphStyle: style])])
    }
    func applicationWillTerminate(_ note: Notification) { if case .building = library.activity { library.cancel() } }
    func application(_ app: NSApplication, open urls: [URL]) { if let disc = urls.first { library.build(from: disc) } }
}

// Helpers: --icon <png> draws the app icon, --game-icon <id> <picture> <png> a game's, --shot <png> [state] [pictures' folder] the window.
@MainActor func write<V: View>(_ view: V, _ size: CGSize, _ scale: CGFloat, _ path: String) {
    let host = NSHostingView(rootView: view.frame(width: size.width, height: size.height))
    host.frame = CGRect(origin: .zero, size: size)
    let off = NSWindow(contentRect: host.frame, styleMask: .borderless, backing: .buffered, defer: false)
    off.contentView = host; off.backgroundColor = .clear; off.appearance = NSAppearance(named: .darkAqua)
    RunLoop.main.run(until: Date().addingTimeInterval(0.6))
    let image = NSBitmapImageRep(bitmapDataPlanes: nil, pixelsWide: Int(size.width * scale), pixelsHigh: Int(size.height * scale), bitsPerSample: 8,
                                 samplesPerPixel: 4, hasAlpha: true, isPlanar: false, colorSpaceName: .deviceRGB, bytesPerRow: 0, bitsPerPixel: 0)!
    image.size = size
    host.cacheDisplay(in: host.bounds, to: image)
    try! image.representation(using: .png, properties: [:])!.write(to: URL(fileURLWithPath: path))
}

@MainActor func launch() {
    let app = NSApplication.shared
    let arguments = CommandLine.arguments
    if arguments.count > 2, ["--icon", "--game-icon", "--shot"].contains(arguments[1]) { app.setActivationPolicy(.prohibited) }
    if arguments.count > 2, arguments[1] == "--icon" {
        write(AppMark().padding(100), CGSize(width: 1024, height: 1024), 1, arguments[2]); exit(0)
    }
    if arguments.count > 4, arguments[1] == "--game-icon" {
        guard let art = NSImage(contentsOfFile: arguments[3]), let hero = Cutout.hero(art) else { exit(1) }
        write(GameIcon(picture: hero).padding(100), CGSize(width: 1024, height: 1024), 1, arguments[4]); exit(0)
    }
    let library = Library(), settings = Settings(), view = ViewState()
    if arguments.count > 2, arguments[1] == "--shot" {
        var art: [String: NSImage] = [:]
        if arguments.count > 4 { for t in Title.all { art[t.id] = NSImage(contentsOfFile: arguments[4] + "/" + t.id + ".bmp") } }
        library.pretend(built: Set(art.keys), pictures: art)
        switch arguments.count > 3 ? arguments[3] : "" {
        case "building": library.activity = .building("toy2"); library.progress = 0.62; library.step = "Compiling the game"
        case "tools": library.activity = .needsTools
        case "problem": library.problem = "This is a different release of Toy Story 2. Only the original English PC disc from 1999 is supported."
        case "controls": write(Controls().background(Palette.night), CGSize(width: 470, height: 500), 2, arguments[2]); exit(0)
        default: break
        }
        write(LauncherView(library: library, settings: settings, view: view), windowSize, 2, arguments[2]); exit(0)
    }
    AppDelegate.shared.library = library
    app.delegate = AppDelegate.shared
    app.setActivationPolicy(.regular)
    let bar = NSMenu(), name = "Buzz Lightyear to the Rescue"
    func submenu(_ title: String, _ items: [NSMenuItem]) {
        let item = NSMenuItem(), menu = NSMenu(title: title)
        items.forEach(menu.addItem); item.submenu = menu; bar.addItem(item)
    }
    submenu(name, [
        NSMenuItem(title: "About " + name, action: #selector(AppDelegate.about(_:)), keyEquivalent: ""), .separator(),
        NSMenuItem(title: "Hide " + name, action: #selector(NSApplication.hide(_:)), keyEquivalent: "h"),
        NSMenuItem(title: "Quit " + name, action: #selector(NSApplication.terminate(_:)), keyEquivalent: "q")])
    submenu("Edit", [NSMenuItem(title: "Copy", action: #selector(NSText.copy(_:)), keyEquivalent: "c"),
                     NSMenuItem(title: "Select All", action: #selector(NSText.selectAll(_:)), keyEquivalent: "a")])
    submenu("Window", [NSMenuItem(title: "Minimize", action: #selector(NSWindow.performMiniaturize(_:)), keyEquivalent: "m"),
                       NSMenuItem(title: "Close", action: #selector(NSWindow.performClose(_:)), keyEquivalent: "w")])
    app.mainMenu = bar
    let window = NSWindow(contentRect: NSRect(origin: .zero, size: windowSize), styleMask: [.titled, .closable, .miniaturizable], backing: .buffered, defer: false)
    window.title = name
    window.isReleasedWhenClosed = false
    window.contentView = NSHostingView(rootView: LauncherView(library: library, settings: settings, view: view))
    window.center()
    window.makeKeyAndOrderFront(nil)
    app.activate()
    func after(_ flag: String) -> String? { arguments.firstIndex(of: flag).flatMap { arguments.count > $0 + 1 ? arguments[$0 + 1] : nil } }
    if let disc = after("--build") { library.build(from: URL(fileURLWithPath: disc)) }
    if let id = after("--play"), let title = Title.all.first(where: { $0.id == id }) { library.play(title, settings) }
    if arguments.contains("--crashed") { library.explainCrash(after("--crashed")) }
    app.run()
}
MainActor.assumeIsolated { launch() }
