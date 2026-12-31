import SwiftUI
import WebKit

struct Viewer: UIViewRepresentable {
    let address: URL
    var defaults = ""
    var minimized = false
    let failed: (String) -> Void
    /// Messages from the page's bottom bar: "bar" when it appears, "disconnect" and "agents" when tapped.
    let said: (String) -> Void

    // Plain http pages have no navigator.clipboard. https pages keep the system one.
    private static let clipboardShim = """
    if (!navigator.clipboard) Object.defineProperty(navigator, 'clipboard', {configurable: true, value: {
      read: async () => {
        const png = await webkit.messageHandlers.clipboard.postMessage(true);
        const type = png ? 'image/png' : 'text/plain';
        const data = png ? Uint8Array.from(atob(png), (c) => c.charCodeAt(0)) : await webkit.messageHandlers.clipboard.postMessage(null);
        return data.length ? [{ types: [type], getType: async () => new Blob([data], { type }) }] : [];
      },
      readText: () => webkit.messageHandlers.clipboard.postMessage(null),
      writeText: (t) => webkit.messageHandlers.clipboard.postMessage(String(t)),
    }});
    """

    func makeCoordinator() -> Coordinator { Coordinator(address: address, failed: failed, said: said) }

    func makeUIView(context: Context) -> WKWebView {
        let config = WKWebViewConfiguration()
        config.allowsInlineMediaPlayback = true
        config.mediaTypesRequiringUserActionForPlayback = []
        config.preferences.isElementFullscreenEnabled = true
        config.userContentController.addUserScript(WKUserScript(
            source: "window.tailremoteNative = { agents: true };" + Self.clipboardShim + Dictation.shim + defaults, injectionTime: .atDocumentStart, forMainFrameOnly: true))
        config.userContentController.addScriptMessageHandler(context.coordinator, contentWorld: .page, name: "clipboard")
        config.userContentController.addScriptMessageHandler(context.coordinator, contentWorld: .page, name: "app")
        config.userContentController.addScriptMessageHandler(context.coordinator, contentWorld: .page, name: "speech")
        let web = WKWebView(frame: .zero, configuration: config)
        context.coordinator.dictation = Dictation { [weak web] in web?.evaluateJavaScript(Dictation.script($0, $1, $2)) }
        web.navigationDelegate = context.coordinator
        web.uiDelegate = context.coordinator
        web.isOpaque = false
        web.backgroundColor = .black
        // iPad turns a trackpad's two-finger scroll into wheel events only while the view can scroll. Fingers stay with
        // the page, and nothing moves or bounces.
        let pad = UIDevice.current.userInterfaceIdiom == .pad
        web.scrollView.isScrollEnabled = pad
        if pad {
            web.scrollView.bounces = false
            web.scrollView.panGestureRecognizer.allowedTouchTypes = [NSNumber(value: UITouch.TouchType.indirectPointer.rawValue)]
            web.scrollView.pinchGestureRecognizer?.isEnabled = false
        }
        web.scrollView.contentInsetAdjustmentBehavior = .never
        web.allowsLinkPreview = false
        web.load(URLRequest(url: address))
        return web
    }

    func updateUIView(_ web: WKWebView, context: Context) {
        guard context.coordinator.minimized != minimized else { return }
        context.coordinator.minimized = minimized
        context.coordinator.tell(web)
        // Keys follow the page on screen.
        if minimized { context.coordinator.dictation?.stop(); web.endEditing(true); web.resignFirstResponder() } else { web.becomeFirstResponder() }
    }

    static func dismantleUIView(_ web: WKWebView, coordinator: Coordinator) {
        web.configuration.userContentController.removeAllScriptMessageHandlers()
        coordinator.dictation?.stop()
        web.stopLoading()
        web.loadHTMLString("", baseURL: nil)
    }

    final class Coordinator: NSObject, WKNavigationDelegate, WKUIDelegate, WKDownloadDelegate, WKScriptMessageHandlerWithReply {
        private let address: URL
        private let failed: (String) -> Void
        private let said: (String) -> Void
        private var saved: [ObjectIdentifier: URL] = [:]
        var minimized = false
        var dictation: Dictation?

        /// accessibilityHidden does not reach the content of a web view, so the page itself becomes inert.
        func tell(_ web: WKWebView) {
            web.evaluateJavaScript("document.body.inert = \(minimized); window.dispatchEvent(new CustomEvent('tailremote-minimized', { detail: \(minimized) })); null")
        }

        init(address: URL, failed: @escaping (String) -> Void, said: @escaping (String) -> Void) {
            self.address = address
            self.failed = failed
            self.said = said
        }

        func userContentController(_ controller: WKUserContentController, didReceive message: WKScriptMessage,
                                   replyHandler: @escaping (Any?, String?) -> Void) {
            guard !minimized, message.frameInfo.isMainFrame, Address.sameOrigin(address, message.webView?.url) else {
                return replyHandler(nil, "Not allowed.")
            }
            if message.name == "speech" {
                let body = message.body as? [String: Any]
                if let id = body?["id"] as? Int { dictation?.start(id, body?["lang"] as? String ?? "") } else { dictation?.stop() }
                replyHandler(nil, nil)
            } else if message.name == "app" {
                said(message.body as? String ?? "")
                replyHandler(nil, nil)
            } else if let text = message.body as? String {
                UIPasteboard.general.string = text
                replyHandler(nil, nil)
            } else if message.body as? Bool == true {
                let picture = UIPasteboard.general.hasImages ? UIPasteboard.general.image?.pngData() : nil
                if let picture, picture.count > 20 << 20 { return replyHandler(nil, "This picture is too large to paste.") }
                replyHandler(picture?.base64EncodedString() ?? "", nil)
            } else {
                replyHandler(UIPasteboard.general.string ?? "", nil)
            }
        }

        func webView(_ webView: WKWebView, decidePolicyFor action: WKNavigationAction,
                     decisionHandler: @escaping (WKNavigationActionPolicy) -> Void) {
            // Only the host may run in here, because the page can use the clipboard bridge.
            guard let url = action.request.url, Address.sameOrigin(address, url) else {
                if action.navigationType == .linkActivated, let url = action.request.url,
                   ["http", "https"].contains(url.scheme?.lowercased() ?? "") {
                    UIApplication.shared.open(url)
                }
                return decisionHandler(.cancel)
            }
            decisionHandler(action.shouldPerformDownload ? .download : .allow)
        }

        // A link for a new tab does nothing by itself in here. decidePolicyFor has already refused other sites.
        func webView(_ webView: WKWebView, createWebViewWith configuration: WKWebViewConfiguration,
                     for action: WKNavigationAction, windowFeatures: WKWindowFeatures) -> WKWebView? {
            if let url = action.request.url { UIApplication.shared.open(url) }
            return nil
        }

        func webView(_ webView: WKWebView, navigationAction: WKNavigationAction, didBecome download: WKDownload) {
            download.delegate = self
        }

        func webView(_ webView: WKWebView, didFailProvisionalNavigation navigation: WKNavigation!, withError error: Error) {
            if (error as NSError).code != NSURLErrorCancelled { failed(error.localizedDescription) }
        }

        // A real iPhone refused play() with NotAllowedError, even muted, despite the configuration above.
        // A call from the app counts as a tap and unlocks the player.
        func webView(_ webView: WKWebView, didFinish navigation: WKNavigation!) {
            // Without this a hardware keyboard and a gamepad reach the page only after the first tap.
            if minimized { tell(webView) } else { webView.becomeFirstResponder() }
            webView.evaluateJavaScript("document.getElementById('screen')?.play().catch(() => {}); null")
        }

        func webViewWebContentProcessDidTerminate(_ webView: WKWebView) {
            dictation?.stop()
            webView.reload()
        }

        func webView(_ webView: WKWebView, requestMediaCapturePermissionFor origin: WKSecurityOrigin,
                     initiatedByFrame frame: WKFrameInfo, type: WKMediaCaptureType,
                     decisionHandler: @escaping (WKPermissionDecision) -> Void) {
            decisionHandler(!minimized && frame.isMainFrame && Address.sameOrigin(address, webView.url) ? .grant : .deny)
        }

        func download(_ download: WKDownload, decideDestinationUsing response: URLResponse, suggestedFilename: String,
                      completionHandler: @escaping (URL?) -> Void) {
            let folder = FileManager.default.urls(for: .documentDirectory, in: .userDomainMask)[0]
            let name = (suggestedFilename as NSString).lastPathComponent
            var file = folder.appendingPathComponent(name)
            var copy = 1
            // WebKit refuses to overwrite an existing file.
            while FileManager.default.fileExists(atPath: file.path) {
                copy += 1
                file = folder.appendingPathComponent("\(copy) \(name)")
            }
            saved[ObjectIdentifier(download)] = file
            completionHandler(file)
        }

        func downloadDidFinish(_ download: WKDownload) {
            guard let file = saved.removeValue(forKey: ObjectIdentifier(download)), let view = download.webView else { return }
            let share = UIActivityViewController(activityItems: [file], applicationActivities: nil)
            share.popoverPresentationController?.sourceView = view
            show(share, over: view)
        }

        func download(_ download: WKDownload, didFailWithError error: Error, resumeData: Data?) {
            saved.removeValue(forKey: ObjectIdentifier(download))
            guard let view = download.webView else { return }
            let alert = UIAlertController(title: "Download failed", message: error.localizedDescription, preferredStyle: .alert)
            alert.addAction(UIAlertAction(title: "OK", style: .default))
            show(alert, over: view)
        }

        private func show(_ controller: UIViewController, over view: UIView) {
            var top = view.window?.rootViewController
            while let next = top?.presentedViewController { top = next }
            top?.present(controller, animated: true)
        }
    }
}
