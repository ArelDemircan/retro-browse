import Cocoa
import CryptoKit

private let kReleaseBase = "https://github.com/ArelDemircan/retro-browse/releases/latest/download/"
private let kModernAsset = "RetroBrowse-Modern-macos.zip"
private let kLegacyAsset = "RetroBrowse-Legacy-macos.zip"
private let kSumsAsset   = "SHA256SUMS.txt"

struct SystemSpecs {
    let ramGB: Double
    let cpuCores: Int
    let osText: String
    let recommendModern: Bool

    static func detect() -> SystemSpecs {
        let ram = Double(ProcessInfo.processInfo.physicalMemory) / (1024.0 * 1024.0 * 1024.0)
        let cores = max(1, ProcessInfo.processInfo.processorCount)
        let ver = ProcessInfo.processInfo.operatingSystemVersion
        let osStr = "macOS \(ver.majorVersion).\(ver.minorVersion)"
        let modern = (ver.majorVersion >= 13) && (ram >= 3.5) && (cores >= 2)
        return SystemSpecs(ramGB: ram, cpuCores: cores, osText: osStr, recommendModern: modern)
    }
}

private func computeSHA256(fileURL: URL) throws -> String {
    let handle = try FileHandle(forReadingFrom: fileURL)
    defer { try? handle.close() }
    var hasher = SHA256()
    while autoreleasepool(invoking: {
        let chunk = handle.readData(ofLength: 1024 * 1024)
        guard !chunk.isEmpty else { return false }
        hasher.update(data: chunk)
        return true
    }) {}
    return hasher.finalize().map { String(format: "%02x", $0) }.joined()
}

private func parseExpectedSHA256(from text: String, assetName: String) -> String? {
    for rawLine in text.components(separatedBy: .newlines) {
        let parts = rawLine.split(whereSeparator: { $0 == " " || $0 == "\t" })
        guard parts.count >= 2 else { continue }
        let hash = String(parts[0]).lowercased()
        var name = String(parts[1])
        if name.hasPrefix("*") { name.removeFirst() }
        if name == assetName && hash.count == 64 {
            return hash
        }
    }
    return nil
}

final class InstallerDelegate: NSObject, NSApplicationDelegate, URLSessionDownloadDelegate {
    private let specs = SystemSpecs.detect()
    private var window: NSWindow!
    private var radioModern: NSButton!
    private var radioLegacy: NSButton!
    private var chkLaunch: NSButton!
    private var statusLabel: NSTextField!
    private var progressBar: NSProgressIndicator!
    private var btnInstall: NSButton!
    private var btnCancel: NSButton!

    private var session: URLSession?
    private var downloadTask: URLSessionDownloadTask?
    private var isInstalling = false
    private var selectedModern = true
    private var launchAfter = true
    private var expectedSHA256 = ""

    func applicationDidFinishLaunching(_ notification: Notification) {
        buildUI()
    }

    func applicationShouldTerminateAfterLastWindowClosed(_ sender: NSApplication) -> Bool {
        return true
    }

    private func buildUI() {
        window = NSWindow(
            contentRect: NSRect(x: 0, y: 0, width: 540, height: 320),
            styleMask: [.titled, .closable, .miniaturizable],
            backing: .buffered,
            defer: false
        )
        window.title = "Retro Browse Yükleyici"
        window.center()

        let content = window.contentView!

        let title = NSTextField(labelWithString: "Retro Browse Çevrimiçi Yükleyici")
        title.font = NSFont.systemFont(ofSize: 20, weight: .semibold)
        title.frame = NSRect(x: 24, y: 270, width: 492, height: 28)
        content.addSubview(title)

        let recText = specs.recommendModern ? "Modern Sürüm" : "Legacy Sürüm"
        let specStr = String(
            format: "Algılanan Sistem: %@ | %.1f GB RAM | %d Çekirdek — Önerilen: %@",
            specs.osText, specs.ramGB, specs.cpuCores, recText
        )
        let specLabel = NSTextField(labelWithString: specStr)
        specLabel.font = NSFont.systemFont(ofSize: 12, weight: .medium)
        specLabel.textColor = .secondaryLabelColor
        specLabel.frame = NSRect(x: 24, y: 244, width: 492, height: 20)
        content.addSubview(specLabel)

        let modernTitle = specs.recommendModern
            ? "Modern Sürüm (Önerilen) — Qt6 WebEngine, tam modern web desteği"
            : "Modern Sürüm — Qt6 WebEngine (macOS 13+ ve 4 GB+ RAM önerilir)"
        let legacyTitle = !specs.recommendModern
            ? "Legacy Sürüm (Önerilen) — Eski Mac / düşük RAM için ultra hafif FLTK motoru"
            : "Legacy Sürüm — Eski Mac / düşük RAM için ultra hafif FLTK motoru"

        radioModern = NSButton(radioButtonWithTitle: modernTitle, target: self, action: #selector(onRadioChanged))
        radioModern.frame = NSRect(x: 26, y: 200, width: 490, height: 22)
        content.addSubview(radioModern)

        radioLegacy = NSButton(radioButtonWithTitle: legacyTitle, target: self, action: #selector(onRadioChanged))
        radioLegacy.frame = NSRect(x: 26, y: 170, width: 490, height: 22)
        content.addSubview(radioLegacy)

        selectedModern = specs.recommendModern
        radioModern.state = selectedModern ? .on : .off
        radioLegacy.state = selectedModern ? .off : .on

        chkLaunch = NSButton(checkboxWithTitle: "Kurulum bitince Retro Browse'u başlat", target: nil, action: nil)
        chkLaunch.state = .on
        chkLaunch.frame = NSRect(x: 26, y: 132, width: 420, height: 22)
        content.addSubview(chkLaunch)

        statusLabel = NSTextField(labelWithString: "Hazır. Başlamak için \"İndir ve Kur\" butonuna tıklayın.")
        statusLabel.font = NSFont.systemFont(ofSize: 12)
        statusLabel.frame = NSRect(x: 24, y: 94, width: 492, height: 20)
        content.addSubview(statusLabel)

        progressBar = NSProgressIndicator(frame: NSRect(x: 24, y: 68, width: 492, height: 20))
        progressBar.style = .bar
        progressBar.minValue = 0
        progressBar.maxValue = 100
        progressBar.isIndeterminate = false
        progressBar.doubleValue = 0
        content.addSubview(progressBar)

        btnCancel = NSButton(title: "İptal", target: self, action: #selector(onCancel))
        btnCancel.frame = NSRect(x: 416, y: 20, width: 100, height: 32)
        btnCancel.bezelStyle = .rounded
        content.addSubview(btnCancel)

        btnInstall = NSButton(title: "İndir ve Kur", target: self, action: #selector(onInstall))
        btnInstall.frame = NSRect(x: 286, y: 20, width: 120, height: 32)
        btnInstall.bezelStyle = .rounded
        btnInstall.keyEquivalent = "\r"
        content.addSubview(btnInstall)

        window.makeKeyAndOrderFront(nil)
        NSApp.activate(ignoringOtherApps: true)
    }

    @objc private func onRadioChanged(_ sender: NSButton) {
        selectedModern = (sender === radioModern)
        radioModern.state = selectedModern ? .on : .off
        radioLegacy.state = selectedModern ? .off : .on
    }

    @objc private func onInstall() {
        guard !isInstalling else { return }
        isInstalling = true
        launchAfter = (chkLaunch.state == .on)
        setControlsEnabled(false)
        updateStatus("SHA-256 doğrulama listesi indiriliyor...")
        setIndeterminate(true)

        let assetName = selectedModern ? kModernAsset : kLegacyAsset
        let sumsURL = URL(string: kReleaseBase + kSumsAsset)!
        let pkgURL  = URL(string: kReleaseBase + assetName)!

        let config = URLSessionConfiguration.default
        config.requestCachePolicy = .reloadIgnoringLocalCacheData
        session = URLSession(configuration: config, delegate: self, delegateQueue: nil)

        let sumTask = session?.dataTask(with: sumsURL) { [weak self] data, response, error in
            guard let self = self else { return }
            if let error = error {
                self.finishWithError("SHA256SUMS.txt indirilemedi: \(error.localizedDescription)")
                return
            }
            if let http = response as? HTTPURLResponse, http.statusCode != 200 {
                self.finishWithError("SHA256SUMS.txt bulunamadı (HTTP \(http.statusCode)).")
                return
            }
            guard let data = data,
                  let text = String(data: data, encoding: .utf8),
                  let hash = parseExpectedSHA256(from: text, assetName: assetName) else {
                self.finishWithError("SHA256SUMS.txt içinde \(assetName) özeti bulunamadı.")
                return
            }
            self.expectedSHA256 = hash
            self.updateStatus("Paket indiriliyor: \(assetName)...")
            self.downloadTask = self.session?.downloadTask(with: pkgURL)
            self.downloadTask?.resume()
        }
        sumTask?.resume()
    }

    @objc private func onCancel() {
        if isInstalling {
            downloadTask?.cancel()
            updateStatus("İptal ediliyor...")
        } else {
            NSApp.terminate(nil)
        }
    }

    private func setControlsEnabled(_ enabled: Bool) {
        radioModern.isEnabled = enabled
        radioLegacy.isEnabled = enabled
        chkLaunch.isEnabled = enabled
        btnInstall.isEnabled = enabled
    }

    private func updateStatus(_ text: String) {
        DispatchQueue.main.async { [weak self] in
            self?.statusLabel.stringValue = text
        }
    }

    private func setIndeterminate(_ flag: Bool) {
        DispatchQueue.main.async { [weak self] in
            guard let bar = self?.progressBar else { return }
            bar.isIndeterminate = flag
            if flag { bar.startAnimation(nil) } else { bar.stopAnimation(nil) }
        }
    }

    private func finishWithError(_ message: String) {
        DispatchQueue.main.async { [weak self] in
            guard let self = self else { return }
            self.isInstalling = false
            self.setIndeterminate(false)
            self.progressBar.doubleValue = 0
            self.statusLabel.stringValue = "Hata: \(message)"
            self.setControlsEnabled(true)
        }
    }

    func urlSession(_ session: URLSession, downloadTask: URLSessionDownloadTask,
                    didWriteData bytesWritten: Int64, totalBytesWritten: Int64, totalBytesExpectedToWrite: Int64) {
        let dlMB = Double(totalBytesWritten) / (1024.0 * 1024.0)
        DispatchQueue.main.async { [weak self] in
            guard let self = self else { return }
            if totalBytesExpectedToWrite > 0 {
                let totMB = Double(totalBytesExpectedToWrite) / (1024.0 * 1024.0)
                let pct = min(100.0, (Double(totalBytesWritten) / Double(totalBytesExpectedToWrite)) * 100.0)
                if self.progressBar.isIndeterminate {
                    self.progressBar.stopAnimation(nil)
                    self.progressBar.isIndeterminate = false
                }
                self.progressBar.doubleValue = pct
                self.statusLabel.stringValue = String(format: "İndiriliyor: %.1f MB / %.1f MB (%.0f%%)", dlMB, totMB, pct)
            } else {
                self.statusLabel.stringValue = String(format: "İndiriliyor: %.1f MB...", dlMB)
            }
        }
    }

    func urlSession(_ session: URLSession, downloadTask: URLSessionDownloadTask, didFinishDownloadingTo location: URL) {
        if let http = downloadTask.response as? HTTPURLResponse, http.statusCode != 200 {
            finishWithError("Sunucu hatası (HTTP \(http.statusCode)).")
            return
        }

        let fm = FileManager.default
        let workDir = fm.temporaryDirectory.appendingPathComponent("retrobrowse-\(UUID().uuidString)")
        let zipURL = workDir.appendingPathComponent("package.zip")
        let extractDir = workDir.appendingPathComponent("extract")

        do {
            try fm.createDirectory(at: workDir, withIntermediateDirectories: true)
            try fm.moveItem(at: location, to: zipURL)
        } catch {
            finishWithError("Geçici paket kaydedilemedi: \(error.localizedDescription)")
            return
        }

        DispatchQueue.global(qos: .userInitiated).async { [weak self] in
            guard let self = self else { return }
            defer { try? fm.removeItem(at: workDir) }

            self.updateStatus("SHA-256 bütünlük doğrulaması yapılıyor...")
            self.setIndeterminate(true)

            do {
                let actualHash = try computeSHA256(fileURL: zipURL)
                guard actualHash == self.expectedSHA256 else {
                    self.finishWithError("SHA-256 doğrulaması başarısız! Paket bozuk veya değiştirilmiş.")
                    return
                }
            } catch {
                self.finishWithError("SHA-256 hesaplanamadı: \(error.localizedDescription)")
                return
            }

            self.updateStatus("Arşiv çıkarılıyor...")
            let ditto = Process()
            ditto.executableURL = URL(fileURLWithPath: "/usr/bin/ditto")
            ditto.arguments = ["-xk", zipURL.path, extractDir.path]
            do {
                try ditto.run()
                ditto.waitUntilExit()
            } catch {
                self.finishWithError("Arşiv açılamadı: \(error.localizedDescription)")
                return
            }

            guard ditto.terminationStatus == 0 else {
                self.finishWithError("Arşiv bozuk veya çıkarılamadı.")
                return
            }

            let appBundleName = self.selectedModern ? "RetroBrowseModern.app" : "RetroBrowseLegacy.app"
            var foundApp: URL?
            if let enumerator = fm.enumerator(at: extractDir, includingPropertiesForKeys: nil) {
                for case let item as URL in enumerator {
                    if item.lastPathComponent == appBundleName {
                        foundApp = item
                        break
                    }
                }
            }

            guard let sourceApp = foundApp else {
                self.finishWithError("Paket içinde \(appBundleName) bulunamadı.")
                return
            }

            let targetParent: URL
            if fm.isWritableFile(atPath: "/Applications") {
                targetParent = URL(fileURLWithPath: "/Applications")
            } else {
                let userApps = fm.homeDirectoryForCurrentUser.appendingPathComponent("Applications")
                try? fm.createDirectory(at: userApps, withIntermediateDirectories: true)
                targetParent = userApps
            }

            let destApp = targetParent.appendingPathComponent(appBundleName)
            self.updateStatus("Kuruluyor: \(destApp.path)")

            do {
                if fm.fileExists(atPath: destApp.path) {
                    try fm.removeItem(at: destApp)
                }
                try fm.moveItem(at: sourceApp, to: destApp)
            } catch {
                self.finishWithError("Uygulama kopyalanamadı: \(error.localizedDescription)")
                return
            }

            // Gatekeeper karantina ozniteligine dokunulmaz (guvenlik geregi)
            DispatchQueue.main.async {
                self.isInstalling = false
                self.setIndeterminate(false)
                self.progressBar.doubleValue = 100
                self.statusLabel.stringValue = "Kurulum tamamlandı ve doğrulandı! (\(destApp.path))"
                self.btnCancel.title = "Kapat"
                self.btnCancel.isEnabled = true

                if self.launchAfter {
                    NSWorkspace.shared.open(destApp)
                }
            }
        }
    }

    func urlSession(_ session: URLSession, task: URLSessionTask, didCompleteWithError error: Error?) {
        guard let err = error else { return }
        if (err as NSError).code == NSURLErrorCancelled {
            finishWithError("Kurulum kullanıcı tarafından iptal edildi.")
        } else {
            finishWithError("İndirme hatası: \(err.localizedDescription)")
        }
    }
}

let app = NSApplication.shared
app.setActivationPolicy(.regular)
let delegate = InstallerDelegate()
app.delegate = delegate
app.run()
