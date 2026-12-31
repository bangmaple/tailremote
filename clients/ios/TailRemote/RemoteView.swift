import SwiftUI
import UIKit

/// The picture of the computer, and what fingers, a mouse and keys do to it.
final class RemoteView: UIView, UITextViewDelegate, UIPointerInteractionDelegate {
    var linux = false
    /// The computer takes a pen with pressure and tilt. Otherwise it is a finger.
    var takesPen = false
    /// The finger is the pointer. Otherwise the screen is a trackpad.
    var direct = false
    /// Modifiers for the next key, from the key row.
    var held: UInt8 = 0 { didSet { if held != oldValue { heldChanged() } } }
    var heldChanged: () -> Void = {}
    var typingChanged: (Bool) -> Void = { _ in }

    private let remote: Remote
    private let arrow = CAShapeLayer()
    private let field = KeyField()
    private var video = CGSize(width: 1920, height: 1080)
    private var zoom = 1.0, left = 0.0, top = 0.0
    /// The pointer, 0 to 1 across the display.
    private var x = 0.5, y = 0.5
    private var buttons: UInt8 = 0
    private var number: UInt32 = 0

    init(_ remote: Remote) {
        self.remote = remote
        super.init(frame: .zero)
        isMultipleTouchEnabled = true
        clipsToBounds = true
        layer.addSublayer(remote.picture.layer)
        let path = CGMutablePath()
        path.addLines(between: [(0, 0), (0, 17), (4, 13.2), (6.8, 19.5), (9.4, 18.4), (6.7, 12.2), (12.2, 12.2)].map { CGPoint(x: $0.0, y: $0.1) })
        path.closeSubpath()
        arrow.path = path
        arrow.fillColor = UIColor.black.cgColor
        arrow.strokeColor = UIColor.white.cgColor
        arrow.lineWidth = 1.2
        layer.addSublayer(arrow)
        field.owner = self
        field.delegate = self
        addSubview(field)
        isAccessibilityElement = true
        accessibilityLabel = words("Screen of the computer")
        accessibilityTraits = .allowsDirectInteraction

        addGestureRecognizer(UIHoverGestureRecognizer(target: self, action: #selector(hover)))
        let scroll = UIPanGestureRecognizer(target: self, action: #selector(scrolled))
        scroll.allowedScrollTypesMask = .all
        scroll.allowedTouchTypes = []
        addGestureRecognizer(scroll)
        addInteraction(UIPointerInteraction(delegate: self))

        remote.sized = { [weak self] in self?.video = $0; self?.place() }
        remote.shaped = { [weak self] in self?.arrow.isHidden = $0 == "none" }
        // Our own finger is ahead of what the computer reports.
        remote.pointed = { [weak self] x, y, visible in
            guard let self else { return }
            arrow.isHidden = !visible
            if fingers.isEmpty, link == nil { (self.x, self.y) = (x, y) }
            place()
        }
    }

    required init?(coder: NSCoder) { nil }

    // Where the picture is.

    private var wide: Double { min(bounds.width, bounds.height * video.width / video.height) * zoom }
    private var high: Double { wide * video.height / video.width }

    override func layoutSubviews() {
        super.layoutSubviews()
        place()
    }

    private func inside(_ at: Double, _ picture: Double, _ view: Double) -> Double {
        picture <= view ? (view - picture) / 2 : max(view - picture, min(0, at))
    }

    private func place() {
        guard bounds.width > 0, bounds.height > 0, video.width > 0, video.height > 0 else { return }
        left = inside(left, wide, bounds.width)
        top = inside(top, high, bounds.height)
        CATransaction.begin()
        CATransaction.setDisableActions(true)
        remote.picture.layer.frame = CGRect(x: left, y: top, width: wide, height: high)
        arrow.position = CGPoint(x: left + x * wide, y: top + y * high)
        CATransaction.commit()
    }

    private func zoom(to next: Double, _ at: CGPoint) {
        let next = min(max(next, 1), 6)
        left = at.x - (at.x - left) * next / zoom
        top = at.y - (at.y - top) * next / zoom
        zoom = next
        place()
    }

    func wholePicture() { zoom(to: 1, .zero) }

    /// Keeps the pointer in sight when the picture is larger than the view.
    private func follow() {
        let margin = min(32, 0.12 * bounds.width), atX = left + x * wide, atY = top + y * high
        left += max(0, margin - atX) - max(0, atX - bounds.width + margin)
        top += max(0, margin - atY) - max(0, atY - bounds.height + margin)
        place()
    }

    // What is sent.

    private var settle: DispatchWorkItem?

    private func next() -> UInt32 {
        number &+= 1
        return number
    }

    private func move(_ toX: Double, _ toY: Double) {
        x = min(max(toX, 0), 1)
        y = min(max(toY, 0), 1)
        // Moves may get lost on the fast channel, so the last one is sent again on the safe one.
        remote.send(buttons == 0 ? Core.mouse : Core.input, Wire.move(held, x, y, next()))
        settle?.cancel()
        if buttons == 0 {
            let last = DispatchWorkItem { [weak self] in
                guard let self else { return }
                remote.send(Core.input, Wire.move(held, x, y, next()))
            }
            settle = last
            DispatchQueue.main.asyncAfter(deadline: .now() + 0.06, execute: last)
        }
        place()
    }

    private func move(to point: CGPoint) {
        guard wide > 0, high > 0 else { return }
        move((point.x - left) / wide, (point.y - top) / high)
    }

    private func press(_ button: UInt8, _ down: Bool) {
        let bit: UInt8 = 1 << button
        guard (buttons & bit != 0) != down else { return }
        buttons ^= bit
        settle?.cancel()
        remote.send(Core.input, Wire.button(down, held, button, x, y, next()))
        if down { forgetText() }
    }

    private func click(_ button: UInt8) {
        press(button, true)
        press(button, false)
    }

    private func wheel(_ dx: Double, _ dy: Double) { remote.send(Core.input, Wire.wheel(held, x, y, dx, dy)) }

    /// One key, with the held ones around it.
    func stroke(_ code: String) {
        let mods = held
        hold(mods, true)
        if linux {
            remote.send(Core.input, Wire.stroke(mods, code))
        } else {
            remote.send(Core.input, Wire.key(true, mods, code))
            remote.send(Core.input, Wire.key(false, mods, code))
        }
        hold(mods, false)
        held = 0
    }

    private func hold(_ mods: UInt8, _ down: Bool) {
        for (bit, name) in ["ShiftLeft", "ControlLeft", "AltLeft", "MetaLeft"].enumerated() where mods & 1 << bit != 0 {
            remote.send(Core.input, Wire.key(down, down ? mods : 0, name))
        }
    }

    private func type(_ text: String) {
        var rest = ""
        func flush() {
            if !rest.isEmpty { remote.send(Core.input, Wire.text(rest)) }
            rest = ""
        }
        for typed in text.unicodeScalars {
            if let code = Wire.code(held == 0 ? typed : typed.properties.lowercaseMapping.unicodeScalars.first ?? typed) {
                flush()
                stroke(code)
            } else {
                rest.unicodeScalars.append(typed)
            }
        }
        flush()
    }

    // Fingers.

    private var fingers: [UITouch] = []
    /// The hand rests on the screen while the pen draws.
    private var drawing = false
    private var last = CGPoint.zero, start = CGPoint.zero
    private var lastTime = 0.0, spread = 0.0, speed = 0.0
    private var most = 0
    private var moved = false, dragging = false, pinching = false, scrolling = false, caught = false
    private var trail: [(time: Double, place: CGPoint)] = []
    private var holding: DispatchWorkItem?
    private var link: CADisplayLink?
    private var pace = CGPoint.zero

    override func touchesBegan(_ touches: Set<UITouch>, with event: UIEvent?) {
        if let mouse = touches.first(where: { $0.type == .indirectPointer }) { return click(mouse, event) }
        if let pen = pencil(touches) {
            forgetText()
            letGoFingers()
            drawing = true
            return draw(pen, .down, event)
        }
        if drawing { return }
        for touch in touches {
            fingers.append(touch)
            most = max(fingers.count, fingers.count == 1 ? 1 : most)
            if fingers.count == 1 { down(touch) } else { startPair() }
        }
    }

    private func down(_ touch: UITouch) {
        caught = link != nil
        endFling()
        moved = false
        dragging = false
        pinching = false
        scrolling = false
        speed = 0
        trail = []
        start = touch.location(in: self)
        last = start
        lastTime = touch.timestamp
        if direct { move(to: start) }
        let hold = DispatchWorkItem { [weak self] in
            guard let self else { return }
            dragging = true
            UIImpactFeedbackGenerator(style: .medium).impactOccurred()
            press(Wire.left, true)
        }
        holding = hold
        DispatchQueue.main.asyncAfter(deadline: .now() + (direct ? 0.38 : 0.48), execute: hold)
    }

    override func touchesMoved(_ touches: Set<UITouch>, with event: UIEvent?) {
        if let mouse = touches.first(where: { $0.type == .indirectPointer }) { return click(mouse, event) }
        if let pen = pencil(touches) { return draw(pen, .move, event) }
        guard let first = fingers.first else { return }
        if most == 1 { one(first) } else if fingers.count >= 2 { more(first.timestamp) }
    }

    override func touchesEnded(_ touches: Set<UITouch>, with event: UIEvent?) {
        if touches.contains(where: { $0.type == .indirectPointer }) { return releaseButtons() }
        if let pen = pencil(touches) { drawing = false; return draw(pen, .up, event) }
        if fingers.isEmpty { return }
        fingers.removeAll(where: touches.contains)
        guard fingers.isEmpty, let time = touches.first?.timestamp else { return }
        holding?.cancel()
        if dragging { press(Wire.left, false) }
        else if !moved, !caught, most <= 2 { click(most == 2 ? Wire.right : Wire.left) }
        else if moved, !pinching, scrolling || direct && most == 1 { fling(time) }
        dragging = false
    }

    override func touchesCancelled(_ touches: Set<UITouch>, with event: UIEvent?) {
        if let pen = pencil(touches) { drawing = false; return draw(pen, .away, event) }
        letGoFingers()
    }

    private func letGoFingers() {
        fingers = []
        holding?.cancel()
        releaseButtons()
        dragging = false
    }

    private func one(_ touch: UITouch) {
        let at = touch.location(in: self), dx = at.x - last.x, dy = at.y - last.y, time = touch.timestamp
        if !moved, hypot(at.x - start.x, at.y - start.y) < 3 { return }
        if !moved, !dragging { holding?.cancel() }
        moved = true
        if !direct {
            let now = hypot(dx, dy) / max(1, (time - lastTime) * 1000)
            speed = time - lastTime > 0.08 ? now : 0.55 * speed + 0.45 * now
            let t = min(max((speed - 0.35) / 1.15, 0), 1), gain = 1 + 0.6 * t * t * (3 - 2 * t)
            move(x + dx * gain / wide, y + dy * gain / high)
            follow()
        } else if dragging {
            move(to: at)
        } else {
            left += dx
            top += dy
            place()
            trail.append((time, at))
        }
        last = at
        lastTime = time
    }

    private var pair: (middle: CGPoint, spread: Double) {
        let a = fingers[0].location(in: self), b = fingers[1].location(in: self)
        return (CGPoint(x: (a.x + b.x) / 2, y: (a.y + b.y) / 2), hypot(a.x - b.x, a.y - b.y))
    }

    private func startPair() {
        if !dragging { holding?.cancel() }
        start = pair.middle
        last = start
        spread = pair.spread
    }

    private func more(_ time: Double) {
        guard !dragging else { return }
        let (at, now) = pair
        if !moved {
            let travel = hypot(at.x - start.x, at.y - start.y), wider = abs(now - spread)
            guard max(travel, wider) >= 12 else { return }
            moved = true
            pinching = most == 2 && wider >= 0.7 * travel && wider >= 10
            scrolling = most == 2 && !pinching
            spread = now
        } else if pinching {
            left += at.x - last.x
            top += at.y - last.y
            zoom(to: zoom * now / max(1, spread), at)
            spread = now
        } else if scrolling {
            wheel(last.x - at.x, last.y - at.y)
            trail.append((time, at))
        } else {
            left += at.x - last.x
            top += at.y - last.y
            place()
        }
        last = at
    }

    private func fling(_ time: Double) {
        let recent = trail.filter { time - $0.time < 0.1 }
        guard let from = recent.first, let to = recent.last, to.time - from.time > 0.005 else { return }
        let seconds = to.time - from.time
        pace = CGPoint(x: (to.place.x - from.place.x) / seconds, y: (to.place.y - from.place.y) / seconds)
        let fast = hypot(pace.x, pace.y)
        guard fast >= 140 else { return }
        if fast > 2800 { pace = CGPoint(x: pace.x * 2800 / fast, y: pace.y * 2800 / fast) }
        link = CADisplayLink(target: self, selector: #selector(glide))
        link?.add(to: .main, forMode: .common)
    }

    @objc private func glide(_ link: CADisplayLink) {
        let seconds = min(0.05, link.targetTimestamp - link.timestamp), dx = pace.x * seconds, dy = pace.y * seconds
        if scrolling {
            wheel(-dx, -dy)
        } else {
            left += dx
            top += dy
            place()
        }
        let slower = exp(-(scrolling ? 5.5 : 7.5) * seconds)
        pace = CGPoint(x: pace.x * slower, y: pace.y * slower)
        if hypot(pace.x, pace.y) < 18 { endFling() }
    }

    private func endFling() {
        link?.invalidate()
        link = nil
    }

    // A pen.

    private func pencil(_ touches: Set<UITouch>) -> UITouch? { takesPen ? touches.first { $0.type == .pencil } : nil }

    private func draw(_ pen: UITouch, _ phase: Wire.Pen, _ event: UIEvent?) {
        guard wide > 0, high > 0 else { return }
        // Several places come in one event. A lost one would be a corner in the line, so all go on the safe channel.
        for touch in phase == .move ? event?.coalescedTouches(for: pen) ?? [pen] : [pen] {
            let at = touch.preciseLocation(in: self)
            x = min(max((at.x - left) / wide, 0), 1)
            y = min(max((at.y - top) / high, 0), 1)
            remote.send(Core.input, Wire.pen(phase, x, y, pressure: touch.maximumPossibleForce > 0 ? touch.force / touch.maximumPossibleForce : 0,
                                             height: touch.altitudeAngle, turn: touch.azimuthAngle(in: self), next()))
        }
        place()
    }

    // A real mouse or trackpad.

    @objc private func hover(_ hover: UIHoverGestureRecognizer) {
        if hover.state == .began || hover.state == .changed { move(to: hover.location(in: self)) }
    }

    @objc private func scrolled(_ pan: UIPanGestureRecognizer) {
        let by = pan.translation(in: self)
        pan.setTranslation(.zero, in: self)
        if by != .zero { wheel(-by.x, -by.y) }
    }

    private func click(_ mouse: UITouch, _ event: UIEvent?) {
        move(to: mouse.location(in: self))
        let mask = event?.buttonMask ?? .primary
        press(Wire.left, mask.contains(.primary))
        press(Wire.right, mask.contains(.secondary))
        press(Wire.middle, mask.contains(.button(3)))
    }

    private func releaseButtons() { for button in [Wire.left, Wire.middle, Wire.right] { press(button, false) } }

    /// The arrow of the computer is the pointer here.
    func pointerInteraction(_ interaction: UIPointerInteraction, styleFor region: UIPointerRegion) -> UIPointerStyle? { .hidden() }

    // A real keyboard.

    private var down: Set<String> = []
    private var again: Timer?

    override var canBecomeFirstResponder: Bool { true }

    override func pressesBegan(_ presses: Set<UIPress>, with event: UIPressesEvent?) {
        if !keys(presses, true) { super.pressesBegan(presses, with: event) }
    }
    override func pressesEnded(_ presses: Set<UIPress>, with event: UIPressesEvent?) {
        if !keys(presses, false) { super.pressesEnded(presses, with: event) }
    }
    override func pressesCancelled(_ presses: Set<UIPress>, with event: UIPressesEvent?) {
        if !keys(presses, false) { super.pressesCancelled(presses, with: event) }
    }

    fileprivate func keys(_ presses: Set<UIPress>, _ on: Bool) -> Bool {
        var known = false
        for key in presses.compactMap(\.key) {
            guard let code = Wire.code(key: key.keyCode.rawValue) else { continue }
            known = true
            let mods = Wire.mods(key.modifierFlags.rawValue)
            remote.send(Core.input, Wire.key(on, mods, code))
            again?.invalidate()
            if on { down.insert(code) } else { down.remove(code) }
            // Linux repeats a key that stays down by itself; iOS reports no repeats.
            guard on, !linux, key.keyCode.rawValue < 224 else { continue }
            again = Timer.scheduledTimer(withTimeInterval: 0.4, repeats: false) { [weak self] _ in
                self?.again = Timer.scheduledTimer(withTimeInterval: 1.0 / 30, repeats: true) { [weak self] _ in
                    MainActor.assumeIsolated { self?.remote.send(Core.input, Wire.key(true, mods, repeated: true, code)) }
                }
            }
        }
        return known
    }

    /// Before the session goes out of sight, so that nothing stays pressed over there.
    func letGo() {
        holding?.cancel()
        settle?.cancel()
        again?.invalidate()
        endFling()
        fingers = []
        releaseButtons()
        for code in down { remote.send(Core.input, Wire.key(false, 0, code)) }
        down = []
        held = 0
    }

    // The keyboard on the screen.

    var typing: Bool { field.isFirstResponder }

    func keyboard(_ show: Bool) { _ = show ? field.becomeFirstResponder() : becomeFirstResponder() }

    /// What the input method believes to be before the cursor.
    private var typed = ""

    func textViewDidChange(_ view: UITextView) {
        let change = Wire.Change(typed, view.text)
        typed = view.text
        for _ in 0..<change.erase { stroke("Backspace") }
        type(change.type)
        if change.type.contains("\n") { forgetText() }
    }

    func textViewDidBeginEditing(_ view: UITextView) { typingChanged(true) }
    func textViewDidEndEditing(_ view: UITextView) {
        forgetText()
        typingChanged(false)
    }

    /// After a click or a special key the cursor over there is somewhere else.
    func forgetText() {
        guard !typed.isEmpty else { return }
        typed = ""
        field.text = ""
    }
}

/// Takes the text of the keyboard on the screen. Input methods such as Telex need a real text to work on.
private final class KeyField: UITextView {
    weak var owner: RemoteView?

    init() {
        super.init(frame: CGRect(x: 0, y: 0, width: 1, height: 1), textContainer: nil)
        alpha = 0.02
        isAccessibilityElement = false
        autocorrectionType = .no
        autocapitalizationType = .none
        spellCheckingType = .no
        smartQuotesType = .no
        smartDashesType = .no
        smartInsertDeleteType = .no
        keyboardAppearance = .dark
        if #available(iOS 17, *) { inlinePredictionType = .no }
    }

    required init?(coder: NSCoder) { nil }

    override func deleteBackward() {
        if text.isEmpty { owner?.stroke("Backspace") } else { super.deleteBackward() }
    }

    override func canPerformAction(_ action: Selector, withSender sender: Any?) -> Bool { false }

    override func pressesBegan(_ presses: Set<UIPress>, with event: UIPressesEvent?) {
        if owner?.keys(presses, true) != true { super.pressesBegan(presses, with: event) }
    }
    override func pressesEnded(_ presses: Set<UIPress>, with event: UIPressesEvent?) {
        if owner?.keys(presses, false) != true { super.pressesEnded(presses, with: event) }
    }
    override func pressesCancelled(_ presses: Set<UIPress>, with event: UIPressesEvent?) {
        if owner?.keys(presses, false) != true { super.pressesCancelled(presses, with: event) }
    }
}

struct RemotePicture: UIViewRepresentable {
    let view: RemoteView
    func makeUIView(context: Context) -> RemoteView { view }
    func updateUIView(_ view: RemoteView, context: Context) {}
}
