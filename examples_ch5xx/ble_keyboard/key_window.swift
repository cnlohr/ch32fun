// Only a focused view handles the test key. Never request global input access.
import AppKit
import Carbon.HIToolbox

guard CommandLine.arguments.count == 4 else { exit(2) }
let model = CommandLine.arguments[1]
let keyboardName = CommandLine.arguments[2]
let button = CommandLine.arguments[3]

private func signalTest(_ message: String) {
    FileHandle.standardOutput.write(Data((message + "\n").utf8))
}

final class KeyWindow: NSView, NSWindowDelegate {
    private let heading = NSTextField(labelWithString: "Test the \(model) keyboard")
    private let hint = NSTextField(labelWithString: "Release \(button), then click Start.")
    private let step = NSTextField(labelWithString: keyboardName)
    private let start = NSButton(title: "Start", target: nil, action: nil)
    private enum Phase { case idle, waiting, tap, held, checking, finished }
    private var phase = Phase.idle

    override var acceptsFirstResponder: Bool { true }

    init() {
        super.init(frame: NSRect(x: 0, y: 0, width: 490, height: 240))
        heading.font = .systemFont(ofSize: 25, weight: .semibold)
        hint.font = .systemFont(ofSize: 15)
        step.font = .monospacedSystemFont(ofSize: 13, weight: .medium)
        step.textColor = .secondaryLabelColor
        start.target = self
        start.action = #selector(begin)
        start.bezelStyle = .rounded
        start.controlSize = .large
        let stack = NSStackView(views: [step, heading, hint, start])
        stack.orientation = .vertical
        stack.alignment = .centerX
        stack.spacing = 14
        stack.translatesAutoresizingMaskIntoConstraints = false
        addSubview(stack)
        NSLayoutConstraint.activate([
            stack.centerXAnchor.constraint(equalTo: centerXAnchor),
            stack.centerYAnchor.constraint(equalTo: centerYAnchor),
            start.widthAnchor.constraint(greaterThanOrEqualToConstant: 120)
        ])
    }

    required init?(coder: NSCoder) { fatalError() }

    @objc private func begin() {
        guard phase == .idle, window?.makeFirstResponder(self) == true else { return }
        phase = .waiting
        start.isHidden = true
        heading.stringValue = "Checking the link…"
        hint.stringValue = "Leave \(button) released and keep this window in front."
        signalTest("START")
    }

    private func cancel() {
        if phase != .finished { signalTest("CANCEL") }
        NSApp.terminate(nil)
    }

    func windowWillClose(_ notification: Notification) { cancel() }
    func windowDidResignKey(_ notification: Notification) {
        if phase != .idle && phase != .finished { cancel() }
    }

    override func keyDown(with event: NSEvent) {
        if phase == .idle { return }
        guard phase == .tap, event.keyCode == kVK_ANSI_A, !event.isARepeat,
              event.modifierFlags.intersection([.command, .control, .option, .shift]).isEmpty
        else { cancel(); return }
        phase = .held
        heading.stringValue = "Release \(button)"
        hint.stringValue = "Mac received the press."
        signalTest("DOWN")
    }

    override func keyUp(with event: NSEvent) {
        if phase == .idle { return }
        guard phase == .held, event.keyCode == kVK_ANSI_A else { cancel(); return }
        phase = .checking
        heading.stringValue = "Checking both reports…"
        hint.stringValue = "Mac received the release. Wait for the link check."
        signalTest("UP")
    }

    func message(_ command: String) {
        guard window?.isKeyWindow == true else { cancel(); return }
        let fields = command.split(separator: " ")
        if fields.count == 3 && fields[0] == "TAP" && (phase == .waiting || phase == .checking) {
            phase = .tap
            step.stringValue = "\(keyboardName)   ·   \(fields[1]) of \(fields[2])"
            heading.stringValue = "Tap \(button) once"
            hint.stringValue = "Press and release the board switch. Avoid other keys."
        } else if command == "FINISH" && phase == .checking {
            phase = .finished
            heading.stringValue = "Keyboard check passed"
            heading.textColor = .systemGreen
            hint.stringValue = "Mac events and board acknowledgements agree."
            signalTest("DONE")
            DispatchQueue.main.asyncAfter(deadline: .now() + 1.3) { NSApp.terminate(nil) }
        } else { cancel() }
    }

    func disconnected() {
        if phase != .finished { NSApp.terminate(nil) }
    }
}

let app = NSApplication.shared
app.setActivationPolicy(.regular)
let view = KeyWindow()
let window = NSWindow(contentRect: view.bounds, styleMask: [.titled, .closable],
                      backing: .buffered, defer: false)
window.isReleasedWhenClosed = false
window.title = keyboardName
window.contentView = view
window.delegate = view
window.center()
window.makeKeyAndOrderFront(nil)
if #available(macOS 14, *) { app.activate() } else { app.activate(ignoringOtherApps: true) }
DispatchQueue.global().async {
    while let line = readLine() {
        DispatchQueue.main.async { view.message(line) }
    }
    DispatchQueue.main.async { view.disconnected() }
}
app.run()
