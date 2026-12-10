// Gsync 的 macOS 原生外壳：一个 WKWebView 窗口承载配置页，不再拉起系统浏览器。
// 启动时若后台服务没起来，就拉起 App 内置的 gsync 守护进程。
import Cocoa
import WebKit

final class AppDelegate: NSObject, NSApplicationDelegate, WKNavigationDelegate {
    private var window: NSWindow!
    private var web: WKWebView!
    private var daemon: Process?
    private var retries = 0
    private let url = URL(string: "http://127.0.0.1:47120")!

    func applicationDidFinishLaunching(_ notification: Notification) {
        buildMenu()
        buildWindow()
        startDaemonIfNeeded()
        loadWithRetry()
    }

    func applicationShouldTerminateAfterLastWindowClosed(_ sender: NSApplication) -> Bool { true }

    func applicationWillTerminate(_ notification: Notification) {
        daemon?.terminate()
    }

    private func buildMenu() {
        let main = NSMenu()
        let appItem = NSMenuItem()
        main.addItem(appItem)
        let appMenu = NSMenu()
        appMenu.addItem(withTitle: "关于 Gsync", action: #selector(NSApplication.orderFrontStandardAboutPanel(_:)), keyEquivalent: "")
        appMenu.addItem(.separator())
        appMenu.addItem(withTitle: "隐藏 Gsync", action: #selector(NSApplication.hide(_:)), keyEquivalent: "h")
        appMenu.addItem(.separator())
        appMenu.addItem(withTitle: "退出 Gsync", action: #selector(NSApplication.terminate(_:)), keyEquivalent: "q")
        appItem.submenu = appMenu

        let viewItem = NSMenuItem()
        main.addItem(viewItem)
        let viewMenu = NSMenu(title: "显示")
        viewMenu.addItem(withTitle: "重新载入", action: #selector(reload), keyEquivalent: "r")
        viewItem.submenu = viewMenu

        NSApp.mainMenu = main
    }

    private func buildWindow() {
        let cfg = WKWebViewConfiguration()
        cfg.preferences.setValue(true, forKey: "developerExtrasEnabled")

        web = WKWebView(frame: .zero, configuration: cfg)
        web.navigationDelegate = self

        window = NSWindow(
            contentRect: NSRect(x: 0, y: 0, width: 1080, height: 760),
            styleMask: [.titled, .closable, .miniaturizable, .resizable],
            backing: .buffered,
            defer: false
        )
        window.title = "游戏存档同步"
        window.contentView = web
        window.minSize = NSSize(width: 420, height: 560)
        window.center()
        window.makeKeyAndOrderFront(nil)
        NSApp.activate(ignoringOtherApps: true)
    }

    private func startDaemonIfNeeded() {
        if reachable() { return }
        guard let exe = Bundle.main.url(forResource: "gsync", withExtension: nil) else {
            showError("App 内缺少 gsync 可执行文件")
            return
        }
        let p = Process()
        p.executableURL = exe
        p.arguments = ["daemon", "--no-open"]
        var env = ProcessInfo.processInfo.environment
        env["GSYNC_NO_BROWSER"] = "1"
        p.environment = env
        do {
            try p.run()
            daemon = p
        } catch {
            showError("后台服务启动失败：\(error.localizedDescription)")
        }
    }

    private func loadWithRetry() {
        if reachable() {
            retries = 0
            web.load(URLRequest(url: url))
            return
        }
        retries += 1
        if retries > 60 {
            showError("本地服务没有启动成功（127.0.0.1:47120）")
            return
        }
        DispatchQueue.main.asyncAfter(deadline: .now() + 0.25) { [weak self] in
            self?.loadWithRetry()
        }
    }

    private func reachable() -> Bool {
        let sem = DispatchSemaphore(value: 0)
        var ok = false
        var req = URLRequest(url: url)
        req.timeoutInterval = 0.4
        URLSession.shared.dataTask(with: req) { _, resp, _ in
            ok = (resp as? HTTPURLResponse)?.statusCode == 200
            sem.signal()
        }.resume()
        _ = sem.wait(timeout: .now() + 0.6)
        return ok
    }

    private func showError(_ text: String) {
        let alert = NSAlert()
        alert.messageText = "Gsync"
        alert.informativeText = text
        alert.alertStyle = .warning
        alert.runModal()
    }

    @objc private func reload() {
        web.reload()
    }

    func webView(_ webView: WKWebView, didFailProvisionalNavigation navigation: WKNavigation!, withError error: Error) {
        DispatchQueue.main.asyncAfter(deadline: .now() + 0.4) { [weak self] in
            self?.loadWithRetry()
        }
    }
}

let app = NSApplication.shared
app.setActivationPolicy(.regular)
let delegate = AppDelegate()
app.delegate = delegate
app.run()
