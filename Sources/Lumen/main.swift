import AppKit
import CoreGraphics
import CoreLocation
import Carbon
import UserNotifications
import Darwin

// Lumen — menu-bar screen filter. No license, no trial, no network.

// MARK: - State

struct FilterState: Codable, Equatable {
    var enabled = false
    var presetName = "Eye Comfort"
    var redFactor = 1.0                // per-preset channel base factors
    var greenFactor = 0.98
    var blueFactor = 0.65
    var intensity = 0.7                // 0...1, how strongly the filter applies
    var dimming = 0.0                  // 0...0.85 delta; brightness *= (1 - dimming)
    var blackPoint = 0.0               // 0...0.1, lift pure black
    var gamma = 1.0                    // 0.5...2.0
    var contrast = 0.0                 // -0.1...0.1 delta; scale = 1 + contrast
    var colorTemperature = 5500.0      // 2700...6500 K
    var redIntensity = 1.0             // 0...1 per-channel blend
    var greenIntensity = 1.0
    var blueIntensity = 1.0
    var isGrayscale = false

    func value(for id: String) -> Double {
        switch id {
        case "intensity": return intensity
        case "dimming": return dimming
        case "blackPoint": return blackPoint
        case "contrast": return contrast
        case "gamma": return gamma
        case "temperature": return colorTemperature
        case "red": return redIntensity
        case "green": return greenIntensity
        case "blue": return blueIntensity
        default: return 0
        }
    }

    mutating func setValue(_ v: Double, for id: String) {
        switch id {
        case "intensity": intensity = v
        case "dimming": dimming = v
        case "blackPoint": blackPoint = v
        case "contrast": contrast = v
        case "gamma": gamma = v
        case "temperature": colorTemperature = v
        case "red": redIntensity = v
        case "green": greenIntensity = v
        case "blue": blueIntensity = v
        default: break
        }
    }

    static func format(_ id: String, _ v: Double) -> String {
        switch id {
        case "temperature": return "\(Int(v))K"
        case "gamma": return String(format: "%.2f", v)
        case "contrast": return String(format: "%+.2f", v)
        case "blackPoint": return String(format: "%.0f%%", v * 100)
        default: return "\(Int((v * 100).rounded()))%"
        }
    }
}

struct FilterPreset: Identifiable, Equatable {
    let id: String
    let name: String
    var state: FilterState
}

// MARK: - Blackbody approximation (Tanner Helland constants, normalized to 6500K)

let kelvinR: Double = 1.292936186
let green6500: Double = 0.9965101329635118
let blue6500: Double = 0.980556503404006

func kelvinFactors(_ kelvin: Double) -> (r: Double, g: Double, b: Double) {
    let t = kelvin / 100.0
    func clamp(_ v: Double) -> Double { min(1.0, max(0.0, v)) }
    let r: Double = t <= 66 ? 1.0 : clamp(kelvinR * pow(t - 60, -0.1332047592))
    let g: Double = t <= 66
        ? clamp(0.3900815788 * log(t) - 0.6318414438)
        : clamp(kelvinR * pow(t - 60, -0.0755148492))
    let b: Double
    if t >= 66 { b = 1.0 }
    else if t <= 19 { b = 0.0 }
    else { b = clamp(0.5432067891 * log(t - 10) - 1.196254089) }
    return (r, g, b)
}

// MARK: - Melanopic display-primary factors (Migraine Precision)

let melanopicCurve: [(Double, Double)] = [
    (380, 0.3), (390, 0.28), (400, 0.25), (410, 0.22), (420, 0.18),
    (430, 0.12), (440, 0.08), (450, 0.06), (460, 0.04), (470, 0.03),
    (480, 0.02), (490, 0.04), (500, 0.1), (510, 0.25), (520, 0.5),
    (530, 0.7), (540, 0.75), (550, 0.72), (560, 0.6), (570, 0.45),
    (580, 0.3), (590, 0.18), (600, 0.15), (610, 0.2), (620, 0.3),
    (630, 0.42), (640, 0.52), (650, 0.58), (660, 0.6), (670, 0.58),
    (680, 0.55), (690, 0.5), (700, 0.45), (710, 0.4), (720, 0.35),
    (730, 0.3), (740, 0.25), (750, 0.22), (760, 0.2), (770, 0.18),
]

func melanopicCurveValue(_ lam: Double) -> Double {
    if lam < 380 { return 0.3 }
    if lam > 780 { return 0.15 }
    for i in 0..<(melanopicCurve.count - 1) {
        let (w0, v0) = melanopicCurve[i]
        let (w1, v1) = melanopicCurve[i + 1]
        if lam >= w0 && lam <= w1 {
            return v0 + (lam - w0) * (v1 - v0) / (w1 - w0)
        }
    }
    return 0.15
}

func melanopicPrimaryFactor(center: Double, sigma: Double) -> Double {
    var num = 0.0, den = 0.0
    var lam = 380.0
    while lam <= 780.0 {
        let d = (lam - center) / sigma
        let w = exp(d * (-0.5 * d))
        num += melanopicCurveValue(lam) * w
        den += w
        lam += 1.0
    }
    return num / den
}

let displayPrimaryFactors: (r: Double, g: Double, b: Double) = {
    (melanopicPrimaryFactor(center: 630, sigma: 30),
     melanopicPrimaryFactor(center: 530, sigma: 35),
     melanopicPrimaryFactor(center: 455, sigma: 25))
}()

// MARK: - Built-in presets

func preset(name: String, id: String, redFactor: Double = 1, greenFactor: Double = 1, blueFactor: Double = 1,
               intensity: Double, dimming: Double = 0, blackPoint: Double = 0, gamma: Double = 1,
               contrast: Double = 0, colorTemperature: Double = 6500,
               redIntensity: Double = 1, greenIntensity: Double = 1, blueIntensity: Double = 1,
               isGrayscale: Bool = false) -> FilterPreset {
    FilterPreset(id: id, name: name, state: FilterState(
        enabled: false, presetName: name,
        redFactor: redFactor, greenFactor: greenFactor, blueFactor: blueFactor,
        intensity: intensity, dimming: dimming, blackPoint: blackPoint,
        gamma: gamma, contrast: contrast, colorTemperature: colorTemperature,
        redIntensity: redIntensity, greenIntensity: greenIntensity, blueIntensity: blueIntensity,
        isGrayscale: isGrayscale))
}

let builtInPresets: [FilterPreset] = [
    preset(name: "Migraine Precision", id: "migrainePrecision",
              redFactor: displayPrimaryFactors.r, greenFactor: displayPrimaryFactors.g, blueFactor: displayPrimaryFactors.b,
              intensity: 0.8),
    preset(name: "FL-41", id: "fl41", redFactor: 0.85, greenFactor: 0.3, blueFactor: 0.2, intensity: 0.85),
    preset(name: "Green Band", id: "greenBand", redFactor: 0.02, greenFactor: 0.75, blueFactor: 0.01,
              intensity: 0.95, dimming: 0.08, contrast: -0.05, greenIntensity: 0.85),
    preset(name: "Notch 480", id: "notch480", redFactor: 0.9, greenFactor: 0.8, blueFactor: 0.05, intensity: 0.75),
    preset(name: "Low Blue", id: "lowBlue", redFactor: 0.95, greenFactor: 0.95, blueFactor: 0.3, intensity: 0.6),
    preset(name: "Sunset", id: "sunset", redFactor: 0.7, greenFactor: 0.4, blueFactor: 0.05,
              intensity: 1.0, dimming: 0.15, blackPoint: 0.05, gamma: 1.1, colorTemperature: 3000),
    preset(name: "Warm Rose", id: "warmRose", redFactor: 0.9, greenFactor: 0.35, blueFactor: 0.25, intensity: 0.8),
    preset(name: "Evening", id: "evening", redFactor: 0.95, greenFactor: 0.8, blueFactor: 0.2,
              intensity: 0.7, dimming: 0.1, blackPoint: 0.02, gamma: 1.1, contrast: -0.1, colorTemperature: 3500),
    preset(name: "Reading", id: "reading", redFactor: 0.95, greenFactor: 0.9, blueFactor: 0.6,
              intensity: 0.5, gamma: 0.95, contrast: 0.1, colorTemperature: 5500),
    preset(name: "Gaming", id: "gaming", redFactor: 1.0, greenFactor: 0.95, blueFactor: 0.5,
              intensity: 0.45, contrast: 0.05, colorTemperature: 6000),
    preset(name: "Eye Comfort", id: "eyeComfort", redFactor: 1.0, greenFactor: 0.98, blueFactor: 0.65,
              intensity: 0.7, contrast: 0.02, colorTemperature: 5500),
    preset(name: "E-Paper", id: "epaper", redFactor: 1.0, greenFactor: 1.0, blueFactor: 1.0,
              intensity: 0.0, dimming: 0.1, blackPoint: 0.03, gamma: 0.95, contrast: -0.1, isGrayscale: true),
]

func defaultsKey(_ s: String) -> String { "lumen.\(s)" }

// MARK: - Gamma table

func buildTransferTable(_ state: FilterState) -> (red: [Float], green: [Float], blue: [Float]) {
    let k = kelvinFactors(state.colorTemperature)
    let kr = min(1.0, k.r / 1.0)
    let kg = min(1.0, k.g / green6500)
    let kb = min(1.0, k.b / blue6500)

    func channel(factor: Double, intensity: Double, kc: Double) -> [Float] {
        let scale = 1.0 - (1.0 - factor) * intensity * state.intensity
        var out: [Float] = []
        out.reserveCapacity(256)
        let dimFactor = 1.0 - state.dimming
        let contrastScale = 1.0 + state.contrast
        let bp = state.blackPoint
        let gamma = state.gamma
        for i in 0..<256 {
            var v = (Double(i) / 255.0) * scale * kc
            v *= dimFactor
            v = 0.5 + contrastScale * (v - 0.5)
            v = bp + (1.0 - bp) * v
            v = min(1.0, max(0.0, v))
            v = pow(v, gamma)
            v = min(1.0, max(0.0, v))
            out.append(Float(v))
        }
        return out
    }
    return (channel(factor: state.redFactor, intensity: state.redIntensity, kc: kr),
            channel(factor: state.greenFactor, intensity: state.greenIntensity, kc: kg),
            channel(factor: state.blueFactor, intensity: state.blueIntensity, kc: kb))
}

// MARK: - Grayscale (private UniversalAccess API, used by E-Paper)

final class GrayscaleController {
    private var handle: UnsafeMutableRawPointer?
    private var fn: (@convention(c) (Bool) -> Void)?
    private var loaded = false
    private var last: Bool?

    func set(_ on: Bool) {
        if !loaded {
            loaded = true
            handle = dlopen("/System/Library/PrivateFrameworks/UniversalAccess.framework/UniversalAccess", RTLD_LAZY)
            if let h = handle, let sym = dlsym(h, "UAGrayscaleSetEnabled") {
                fn = unsafeBitCast(sym, to: (@convention(c) (Bool) -> Void).self)
            }
        }
        guard let f = fn else { return }
        if last == on { return }
        last = on
        f(on)
    }
}

// MARK: - Gamma engine

final class GammaEngine {
    private var originals: [CGDirectDisplayID: (count: Int, red: [Float], green: [Float], blue: [Float])] = [:]
    private let storeURL: URL = {
        let dir = FileManager.default.urls(for: .applicationSupportDirectory, in: .userDomainMask)[0]
            .appendingPathComponent("Lumen", isDirectory: true)
        try? FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
        return dir.appendingPathComponent("original_gamma.json")
    }()

    func loadOriginals() {
        guard let data = try? Data(contentsOf: storeURL),
              let dict = try? JSONSerialization.jsonObject(with: data) as? [String: [String: Any]]
        else { return }
        for (id, channels) in dict {
            guard let disp = UInt32(id),
                  let r = channels["red"] as? [Double], let g = channels["green"] as? [Double], let b = channels["blue"] as? [Double],
                  r.count == g.count, g.count == b.count, !r.isEmpty else { continue }
            let count = r.count
            // A crash-saved table could be truncated or corrupted. Only ever hand the
            // display well-formed finite values in 0...1; anything else is discarded.
            let valid = { (channel: [Double]) in
                channel.allSatisfy { $0.isFinite && $0 >= 0 && $0 <= 1 }
            }
            guard valid(r), valid(g), valid(b) else { continue }
            let entry = (count: count, red: r.map { Float($0) }, green: g.map { Float($0) }, blue: b.map { Float($0) })
            originals[CGDirectDisplayID(disp)] = entry
            // Restore factory table left behind by a previous crash.
            CGSetDisplayTransferByTable(CGDirectDisplayID(disp), UInt32(count), entry.red, entry.green, entry.blue)
        }
        if !originals.isEmpty { try? FileManager.default.removeItem(at: storeURL) }
    }

    private func captureOriginals() {
        var count: UInt32 = 0
        guard CGGetOnlineDisplayList(0, nil, &count) == .success, count > 0 else { return }
        var ids = [CGDirectDisplayID](repeating: 0, count: Int(count))
        guard CGGetOnlineDisplayList(count, &ids, &count) == .success else { return }
        for id in ids {
            var red = [Float](repeating: 0, count: 1024), green = red, blue = red
            var size: UInt32 = 0
            guard CGGetDisplayTransferByTable(id, 1024, &red, &green, &blue, &size) == .success, size > 0 else { continue }
            let n = Int(size)
            originals[id] = (n, Array(red[0..<n]), Array(green[0..<n]), Array(blue[0..<n]))
        }
        var dict: [String: [String: [Double]]] = [:]
        for (id, t) in originals {
            dict[String(id)] = ["red": t.red.map { Double($0) },
                                "green": t.green.map { Double($0) },
                                "blue": t.blue.map { Double($0) }]
        }
        if let data = try? JSONSerialization.data(withJSONObject: dict) { try? data.write(to: storeURL) }
    }

    func apply(_ state: FilterState) {
        if originals.isEmpty { captureOriginals() }
        let table = buildTransferTable(state)
        var count: UInt32 = 0
        guard CGGetOnlineDisplayList(0, nil, &count) == .success, count > 0 else { return }
        var ids = [CGDirectDisplayID](repeating: 0, count: Int(count))
        guard CGGetOnlineDisplayList(count, &ids, &count) == .success else { return }
        for id in ids {
            CGSetDisplayTransferByTable(id, 256, table.red, table.green, table.blue)
        }
    }

    func restore() {
        for (id, t) in originals {
            CGSetDisplayTransferByTable(id, UInt32(t.count), t.red, t.green, t.blue)
        }
        if originals.isEmpty { CGDisplayRestoreColorSyncSettings() }
        try? FileManager.default.removeItem(at: storeURL)
        originals.removeAll()
    }
}

// MARK: - Sunset / sunrise (NOAA approximation)

func solarTimes(latitude: Double, longitude: Double, date: Date) -> (sunset: Date?, sunrise: Date?) {
    var cal = Calendar(identifier: .gregorian); cal.timeZone = .current
    let yday = cal.ordinality(of: .day, in: .year, for: date) ?? 1
    func calc(_ isSunset: Bool) -> Date? {
        let lngHour = longitude / 15.0
        let t = Double(yday) + ((isSunset ? 12 : 0) - lngHour) / 24.0
        let M = (0.9856 * t) - 3.289
        let sinM = sin((M * Double.pi) / 180)
        let sin2M = sin((2 * M * Double.pi) / 180)
        var L = M + (1.916 * sinM) + (0.020 * sin2M) + 282.634
        L = fmod(L + 360, 360)
        var RA = (L - (1.916 * sinM) - (0.020 * sin2M)) / 15.0
        let lQuadrant = floor(L / 90) * 90
        let raQuadrant = floor(RA / 90) * 90
        RA = RA + (lQuadrant - raQuadrant)
        if RA < 0 { RA += 24 }
        let sinDec = sin((L * Double.pi) / 180) * sin(23.44 * Double.pi / 180)
        let cosDec = cos(asin(sinDec))
        let cosH = cos((90.833 * Double.pi) / 180 - asin(sinDec)) / cosDec
        guard abs(cosH) <= 1 else { return nil }
        let acosH = acos(cosH) * 180 / Double.pi
        let H: Double = isSunset ? 360 - acosH : acosH
        let T = H / 15 + RA - 0.06571 * Double(yday) - 6.622
        var UT = fmod(T - lngHour + 24, 24)
        if UT < 0 { UT += 24 }
        let secs = UT * 3600
        let hour = Int(secs / 3600)
        let minute = Int((secs.truncatingRemainder(dividingBy: 3600)) / 60)
        return cal.date(bySettingHour: hour, minute: minute, second: 0, of: date)
    }
    return (calc(true), calc(false))
}

// MARK: - Keyboard backlight (private API, best-effort, no-op if unavailable)

final class KeyboardDimmer {
    private var savedLevel: Double?
    private var savedAuto: Bool?

    func dim(to level: Double) {
        guard let cls = NSClassFromString("KeyboardBrightnessClient") as? NSObject.Type else { return }
        let client = cls.init()
        let getLevelSel = NSSelectorFromString("brightnessForKeyboard:")
        let getAutoSel = NSSelectorFromString("isAutoBrightnessEnabledForKeyboard:")
        let setLevelSel = NSSelectorFromString("setBrightness:forKeyboard:")
        let setAutoSel = NSSelectorFromString("enableAutoBrightness:forKeyboard:")
        guard client.responds(to: getLevelSel), client.responds(to: setLevelSel) else { return }
        let keyboardsSel = NSSelectorFromString("keyboardIDs")
        let keyboards: [Any] = client.responds(to: keyboardsSel)
            ? (client.perform(keyboardsSel)?.takeRetainedValue() as? [Any]) ?? []
            : []
        for kb in keyboards {
            if savedLevel == nil {
                savedLevel = (client.perform(getLevelSel, with: kb)?.takeUnretainedValue() as? NSNumber)?.doubleValue
            }
            if savedAuto == nil {
                savedAuto = (client.perform(getAutoSel, with: kb)?.takeUnretainedValue() as? NSNumber)?.boolValue
            }
            if client.responds(to: setAutoSel) { client.perform(setAutoSel, with: NSNumber(value: false), with: kb) }
            client.perform(setLevelSel, with: NSNumber(value: level), with: kb)
        }
    }

    func restore() {
        guard let cls = NSClassFromString("KeyboardBrightnessClient") as? NSObject.Type else { return }
        let client = cls.init()
        let setLevelSel = NSSelectorFromString("setBrightness:forKeyboard:")
        let setAutoSel = NSSelectorFromString("enableAutoBrightness:forKeyboard:")
        guard client.responds(to: setLevelSel) else { return }
        let keyboardsSel = NSSelectorFromString("keyboardIDs")
        let keyboards: [Any] = client.responds(to: keyboardsSel)
            ? (client.perform(keyboardsSel)?.takeRetainedValue() as? [Any]) ?? []
            : []
        for kb in keyboards {
            if let l = savedLevel { client.perform(setLevelSel, with: NSNumber(value: l), with: kb) }
            if let a = savedAuto, client.responds(to: setAutoSel) {
                client.perform(setAutoSel, with: NSNumber(value: a), with: kb)
            }
        }
        savedLevel = nil; savedAuto = nil
    }
}

// MARK: - App

func hotKeyHandler(_ nextHandler: EventHandlerRef?, _ event: EventRef?, _ userData: UnsafeMutableRawPointer?) -> OSStatus {
    guard let userData else { return OSStatus(eventNotHandledErr) }
    Unmanaged<AppDelegate>.fromOpaque(userData).takeUnretainedValue().hotkeyFired()
    return noErr
}

final class AppDelegate: NSObject, NSApplicationDelegate, NSPopoverDelegate, CLLocationManagerDelegate {
    var statusItem: NSStatusItem?
    var popover: NSPopover?
    let engine = GammaEngine()
    let keyboard = KeyboardDimmer()
    let grayscale = GrayscaleController()
    var suppressGrayscale = false
    private(set) var state = FilterState()
    var pausedUntil: Date?
    var scheduleEnabled = false
    var scheduleMode = "custom" // custom | sunset
    var scheduleStartMinutes = 19 * 60
    var scheduleEndMinutes = 7 * 60
    var overrideUntil: Date?
    var breakIntervalMinutes = 0 // 0 = off
    var locationManager: CLLocationManager?
    var lastLocation: CLLocation?

    // Effective filter state; the schedule decides without rewriting saved state.
    var effectiveOn: Bool {
        if let until = pausedUntil, Date() < until { return false }
        if scheduleEnabled, overrideUntil == nil { return shouldBeOn() }
        return state.enabled
    }

    func setState(_ new: FilterState) {
        state = new
        if let d = try? JSONEncoder().encode(new) { UserDefaults.standard.set(d, forKey: defaultsKey("filter")) }
        applyState()
    }

    func applicationDidFinishLaunching(_ notification: Notification) {
        NSApplication.shared.setActivationPolicy(.accessory)
        engine.loadOriginals()
        if let d = UserDefaults.standard.data(forKey: defaultsKey("filter")),
           let s = try? JSONDecoder().decode(FilterState.self, from: d) { state = s }
        loadSettings()
        let lm = CLLocationManager()
        lm.delegate = self
        lm.desiredAccuracy = kCLLocationAccuracyKilometer
        locationManager = lm
        buildStatusItem()
        buildPopover()
        registerHotkey()
        _ = scheduleTimer
        applyState()
        // Launched by double-click: show the popover so something visibly opens.
        DispatchQueue.main.asyncAfter(deadline: .now() + 0.25) { [weak self] in
            self?.showPopover()
        }
    }

    func applicationShouldHandleReopen(_ sender: NSApplication, hasVisibleWindows flag: Bool) -> Bool {
        showPopover()
        return true
    }

    func locationManager(_ manager: CLLocationManager, didUpdateLocations locations: [CLLocation]) {
        lastLocation = locations.last
    }
    func locationManager(_ manager: CLLocationManager, didFailWithError error: Error) {}
    func locationManagerDidChangeAuthorization(_ manager: CLLocationManager) {
        if manager.authorizationStatus == .authorizedAlways {
            manager.requestLocation()
        }
    }

    func applicationWillTerminate(_ notification: Notification) {
        engine.restore()
        keyboard.restore()
        if let ref = hotKeyHandlerRef { RemoveEventHandler(ref) }
        if let ref = hotKeyRef { UnregisterEventHotKey(ref) }
        if !suppressGrayscale { grayscale.set(false) }
    }

    func loadSettings() {
        let d = UserDefaults.standard
        scheduleEnabled = d.bool(forKey: defaultsKey("scheduleEnabled"))
        scheduleMode = d.string(forKey: defaultsKey("scheduleMode")) ?? "custom"
        if d.object(forKey: defaultsKey("scheduleStart")) != nil { scheduleStartMinutes = d.integer(forKey: defaultsKey("scheduleStart")) }
        if d.object(forKey: defaultsKey("scheduleEnd")) != nil { scheduleEndMinutes = d.integer(forKey: defaultsKey("scheduleEnd")) }
        breakIntervalMinutes = d.integer(forKey: defaultsKey("breakInterval"))
    }

    func persistSettings() {
        let d = UserDefaults.standard
        d.set(scheduleEnabled, forKey: defaultsKey("scheduleEnabled"))
        d.set(scheduleMode, forKey: defaultsKey("scheduleMode"))
        d.set(scheduleStartMinutes, forKey: defaultsKey("scheduleStart"))
        d.set(scheduleEndMinutes, forKey: defaultsKey("scheduleEnd"))
        d.set(breakIntervalMinutes, forKey: defaultsKey("breakInterval"))
    }

    func applyState() {
        let now = Date()
        if let until = pausedUntil, now >= until { pausedUntil = nil }
        if let until = overrideUntil, now >= until { overrideUntil = nil }
        let on = effectiveOn
        if on {
            engine.apply(state)
            if state.dimming < 0.98 { keyboard.dim(to: 1.0 - state.dimming) } else { keyboard.restore() }
        } else {
            engine.restore()
            keyboard.restore()
        }
        if !suppressGrayscale {
            grayscale.set(on && state.isGrayscale)
        }
        updateIcon()
        (popover?.contentViewController as? ContentViewController)?.refresh()
    }

    func shouldBeOn() -> Bool {
        if scheduleMode == "sunset", let loc = lastLocation {
            let times = solarTimes(latitude: loc.coordinate.latitude, longitude: loc.coordinate.longitude, date: Date())
            guard let sunset = times.sunset, let sunrise = times.sunrise else { return state.enabled }
            let now = Date()
            return now >= sunset || now < sunrise
        }
        let cal = Calendar.current
        let mins = cal.component(.hour, from: Date()) * 60 + cal.component(.minute, from: Date())
        if scheduleStartMinutes <= scheduleEndMinutes {
            return mins >= scheduleStartMinutes && mins < scheduleEndMinutes
        }
        return mins >= scheduleStartMinutes || mins < scheduleEndMinutes
    }

    var scheduleTimer: Timer {
        struct Holder { static var timer: Timer? }
        if Holder.timer == nil {
            Holder.timer = Timer.scheduledTimer(withTimeInterval: 30, repeats: true) { [weak self] _ in self?.tick() }
        }
        return Holder.timer!
    }
    func tick() {
        applyState()
        if effectiveOn, breakIntervalMinutes > 0,
           let last = UserDefaults.standard.object(forKey: defaultsKey("lastBreak")) as? Date,
           Date().timeIntervalSince(last) >= Double(breakIntervalMinutes) * 60 {
            notifyBreak(); UserDefaults.standard.set(Date(), forKey: defaultsKey("lastBreak"))
        }
    }
    func notifyBreak() {
        let c = UNMutableNotificationContent()
        c.title = "Time for a 20-second break"
        c.body = "Look at something 20 feet away to relax your eyes."
        let req = UNNotificationRequest(identifier: UUID().uuidString, content: c, trigger: nil)
        UNUserNotificationCenter.current().add(req)
    }

    // MARK: UI

    func buildStatusItem() {
        statusItem = NSStatusBar.system.statusItem(withLength: NSStatusItem.variableLength)
        statusItem?.button?.target = self
        statusItem?.button?.action = #selector(togglePopover)
        updateIcon()
    }
    func updateIcon() {
        statusItem?.button?.image = NSImage(systemSymbolName: effectiveOn ? "sunset.fill" : "sun.max",
                                           accessibilityDescription: effectiveOn ? "Lumen on" : "Lumen off")
    }
    @objc func togglePopover() {
        guard let popover = popover else { return }
        if popover.isShown { popover.performClose(nil) }
        else { showPopover() }
    }
    func showPopover() {
        guard let button = statusItem?.button, let popover = popover else { return }
        if !popover.isShown {
            popover.show(relativeTo: button.bounds, of: button, preferredEdge: .minY)
        }
    }

    func buildPopover() {
        let p = NSPopover()
        p.delegate = self
        p.contentViewController = ContentViewController(delegate: self)
        p.behavior = .transient
        p.contentSize = NSSize(width: 420, height: 600)
        popover = p
    }

    // MARK: Hotkey (Control+Shift+E)

    private var hotKeyRef: EventHotKeyRef?
    private var hotKeyHandlerRef: EventHandlerRef?
    func registerHotkey() {
        var eventType = EventTypeSpec(eventClass: OSType(kEventClassKeyboard), eventKind: OSType(kEventHotKeyPressed))
        // The handler receives a raw pointer to self. self owns the delegate for
        // the lifetime of the process and removes the handler in applicationWillTerminate,
        // so the pointer is never dangling.
        InstallEventHandler(GetApplicationEventTarget(), hotKeyHandler, 1, &eventType, Unmanaged.passUnretained(self).toOpaque(), &hotKeyHandlerRef)
        let hotKeyID = EventHotKeyID(signature: OSType(0x4C554D31), id: 1) // "LUM1"
        RegisterEventHotKey(UInt32(kVK_ANSI_E), UInt32(controlKey | shiftKey), hotKeyID, GetApplicationEventTarget(), 0, &hotKeyRef)
    }
    func hotkeyFired() { toggleFilter() }

    func toggleFilter() {
        var s = state; s.enabled.toggle()
        if scheduleEnabled { overrideUntil = nextScheduleBoundary() }
        setState(s)
    }
    func nextScheduleBoundary() -> Date {
        let cal = Calendar.current
        let now = Date()
        let candidates = [scheduleStartMinutes, scheduleEndMinutes].compactMap { mins -> Date? in
            cal.date(bySettingHour: mins / 60, minute: mins % 60, second: 0, of: now)
        }
        return candidates.first { $0 > now } ?? cal.date(byAdding: .day, value: 1, to: now)!
    }
    func pause(for minutes: Double) {
        pausedUntil = Date().addingTimeInterval(minutes * 60)
        applyState()
    }

    func popoverDidClose(_ notification: Notification) { (popover?.contentViewController as? ContentViewController)?.refresh() }
}

// MARK: - Popover content

/// AppKit exposes an NSSlider's *cell* as the accessibility element, so the label
/// must be set on the cell or VoiceOver announces only "slider". The value is
/// served from the view so it can be the formatted on-screen text ("75%").
final class AccessibleSlider: NSSlider {
    var axLabel = "" { didSet { cell?.setAccessibilityLabel(axLabel) } }
    var axValue = "" { didSet { cell?.setAccessibilityValue(axValue) } }
    override func accessibilityValue() -> Any? { axValue.isEmpty ? super.accessibilityValue() : axValue }
}

/// Preset button that exposes whether it is the active preset.
final class PresetButton: NSButton {
    var axSelected = false
    override func accessibilityValue() -> Any? { axSelected ? "selected" : nil }
}

final class ContentViewController: NSViewController {
    let app: AppDelegate
    private var toggleButton: NSButton?
    private var sliders: [String: AccessibleSlider] = [:]
    private var valueFields: [String: NSTextField] = [:]
    private var presetButtons: [String: PresetButton] = [:]

    init(delegate: AppDelegate) { app = delegate; super.init(nibName: nil, bundle: nil) }
    required init?(coder: NSCoder) { fatalError("init(coder:) has not been implemented") }

    override func loadView() {
        let root = NSStackView()
        root.orientation = .vertical; root.spacing = 10
        root.translatesAutoresizingMaskIntoConstraints = false
        let scroll = NSScrollView()
        scroll.hasVerticalScroller = true
        scroll.drawsBackground = false
        scroll.documentView = root
        view = scroll
        root.leadingAnchor.constraint(equalTo: scroll.contentView.leadingAnchor, constant: 12).isActive = true
        root.trailingAnchor.constraint(equalTo: scroll.contentView.trailingAnchor, constant: -12).isActive = true
        root.topAnchor.constraint(equalTo: scroll.contentView.topAnchor, constant: 12).isActive = true
        root.bottomAnchor.constraint(equalTo: scroll.contentView.bottomAnchor, constant: -12).isActive = true

        let toggle = NSButton(checkboxWithTitle: "Filter", target: self, action: #selector(toggleButton(_:)))
        toggle.identifier = NSUserInterfaceItemIdentifier(rawValue: "toggle")
        toggleButton = toggle
        root.addArrangedSubview(toggle)

        for chunk in stride(from: 0, to: builtInPresets.count, by: 4) {
            let row = NSStackView()
            row.orientation = .horizontal; row.spacing = 6; row.distribution = .fillEqually
            for p in builtInPresets[chunk..<min(chunk + 4, builtInPresets.count)] {
                let b = PresetButton(title: p.name, target: self, action: #selector(presetButton(_:)))
                b.identifier = NSUserInterfaceItemIdentifier(rawValue: p.name)
                presetButtons[p.name] = b
                row.addArrangedSubview(b)
            }
            root.addArrangedSubview(row)
        }

        for (label, id, range) in [
            ("Intensity", "intensity", 0.0...1.0),
            ("Dimming", "dimming", 0.0...0.85),
            ("Black Point", "blackPoint", 0.0...0.1),
            ("Contrast", "contrast", -0.1...0.1),
            ("Gamma", "gamma", 0.5...2.0),
            ("Temperature", "temperature", 2700.0...6500.0),
            ("Red Int.", "red", 0.0...1.0),
            ("Green Int.", "green", 0.0...1.0),
            ("Blue Int.", "blue", 0.0...1.0),
        ] {
            let labelField = NSTextField(labelWithString: label)
            labelField.font = .systemFont(ofSize: 12)
            let valueField = NSTextField(labelWithString: "")
            valueField.font = .systemFont(ofSize: 12)
            valueField.alignment = .right
            valueField.setContentHuggingPriority(.defaultHigh, for: .horizontal)
            let slider = AccessibleSlider(value: app.state.value(for: id), minValue: range.lowerBound, maxValue: range.upperBound, target: self, action: #selector(sliderChanged(_:)))
            slider.identifier = NSUserInterfaceItemIdentifier(rawValue: id)
            // NSSlider opts out of keyboard focus by default; a keyboard-only user
            // could otherwise never reach it. Turn it on so Tab lands here.
            slider.refusesFirstResponder = false
            slider.axLabel = label
            valueField.stringValue = FilterState.format(id, slider.doubleValue)
            slider.axValue = valueField.stringValue
            let header = NSStackView(views: [labelField, valueField])
            header.orientation = .horizontal; header.distribution = .fill
            let wrap = NSStackView(views: [header, slider])
            wrap.orientation = .vertical; wrap.spacing = 2
            sliders[id] = slider
            valueFields[id] = valueField
            root.addArrangedSubview(wrap)
        }

        let pauseRow = NSStackView()
        pauseRow.orientation = .horizontal; pauseRow.spacing = 6
        for (label, mins) in [("Pause 15 min", 15.0), ("Pause 1 hour", 60.0)] {
            let b = NSButton(title: label, target: self, action: #selector(pauseButton(_:)))
            b.identifier = NSUserInterfaceItemIdentifier(rawValue: String(mins))
            pauseRow.addArrangedSubview(b)
        }
        root.addArrangedSubview(pauseRow)

        let sched = NSButton(checkboxWithTitle: "Automatic schedule", target: self, action: #selector(scheduleToggle(_:)))
        sched.state = app.scheduleEnabled ? .on : .off
        root.addArrangedSubview(sched)
        let mode = NSSegmentedControl()
        mode.segmentCount = 2
        mode.setLabel("Custom times", forSegment: 0)
        mode.setLabel("Sunset to sunrise", forSegment: 1)
        mode.selectedSegment = app.scheduleMode == "sunset" ? 1 : 0
        mode.target = self; mode.action = #selector(modeChanged(_:))
        root.addArrangedSubview(mode)
        let start = NSDatePicker()
        start.datePickerStyle = .textField
        start.datePickerElements = NSDatePicker.ElementFlags(rawValue: 0x000c)
        start.dateValue = minutesToDate(app.scheduleStartMinutes)
        start.target = self; start.action = #selector(startChanged(_:))
        start.setAccessibilityLabel("Schedule start time")
        let end = NSDatePicker()
        end.datePickerStyle = .textField
        end.datePickerElements = NSDatePicker.ElementFlags(rawValue: 0x000c)
        end.dateValue = minutesToDate(app.scheduleEndMinutes)
        end.target = self; end.action = #selector(endChanged(_:))
        end.setAccessibilityLabel("Schedule end time")
        let times = NSStackView(views: [NSTextField(labelWithString: "From"), start, NSTextField(labelWithString: "to"), end])
        times.orientation = .horizontal; times.spacing = 6
        root.addArrangedSubview(times)

        let breaks = NSPopUpButton()
        breaks.addItems(withTitles: ["Break reminders: Off", "Every 20 min", "Every 30 min", "Every 60 min"])
        breaks.selectItem(at: app.breakIntervalMinutes == 20 ? 1 : app.breakIntervalMinutes == 30 ? 2 : app.breakIntervalMinutes == 60 ? 3 : 0)
        breaks.target = self; breaks.action = #selector(breaksChanged(_:))
        breaks.setAccessibilityLabel("Break reminders")
        root.addArrangedSubview(breaks)

        let quit = NSButton(title: "Quit Lumen", target: self, action: #selector(quit(_:)))
        root.addArrangedSubview(quit)

        // Explicit key-view loop in visual order. AppKit does not auto-compute one
        // across nested stack views, which left every control after the first slider
        // unreachable from the keyboard.
        let sliderOrder = ["intensity", "dimming", "blackPoint", "contrast", "gamma", "temperature", "red", "green", "blue"]
        var chain: [NSView] = [toggle]
        chain += builtInPresets.compactMap { presetButtons[$0.name] }
        chain += sliderOrder.compactMap { sliders[$0] }
        chain += pauseRow.subviews
        chain += [sched, mode, start, end, breaks, quit]
        for (a, b) in zip(chain, chain.dropFirst()) { a.nextKeyView = b }
        chain.last?.nextKeyView = toggle   // wrap inside the popover
        view.window?.initialFirstResponder = toggle

        refresh()
    }

    func minutesToDate(_ mins: Int) -> Date {
        let cal = Calendar.current
        return cal.date(bySettingHour: mins / 60, minute: mins % 60, second: 0, of: Date()) ?? Date()
    }

    /// Update existing controls in place. Never rebuild the view from an action.
    func refresh() {
        guard isViewLoaded, let toggle = toggleButton else { return }
        let on = app.effectiveOn
        toggle.state = on ? .on : .off
        toggle.title = on ? "Filter on" : "Filter off"
        for (id, slider) in sliders {
            let v = app.state.value(for: id)
            slider.doubleValue = v
            let text = FilterState.format(id, v)
            valueFields[id]?.stringValue = text
            slider.axValue = text
        }
        // Expose which preset is active; otherwise the only indicator is icon colour.
        for (name, b) in presetButtons {
            b.axSelected = on && app.state.presetName == name
        }
    }

    @objc func sliderChanged(_ s: AccessibleSlider) {
        guard let id = s.identifier?.rawValue else { return }
        var st = app.state
        st.setValue(s.doubleValue, for: id)
        let text = FilterState.format(id, s.doubleValue)
        valueFields[id]?.stringValue = text
        s.axValue = text
        app.setState(st)
    }
    @objc func toggleButton(_ b: NSButton) { app.toggleFilter(); refresh() }
    @objc func presetButton(_ b: NSButton) {
        guard let name = b.identifier?.rawValue, let p = builtInPresets.first(where: { $0.name == name }) else { return }
        var st = p.state; st.enabled = true; st.presetName = name
        app.setState(st)
        refresh()
    }
    @objc func pauseButton(_ b: NSButton) {
        guard let m = Double(b.identifier?.rawValue ?? "") else { return }
        app.pause(for: m)
    }
    @objc func scheduleToggle(_ b: NSButton) {
        app.scheduleEnabled = (b.state == .on); app.persistSettings(); app.applyState()
    }
    @objc func modeChanged(_ s: NSSegmentedControl) {
        app.scheduleMode = s.selectedSegment == 1 ? "sunset" : "custom"
        app.persistSettings()
        if app.scheduleMode == "sunset" {
            if app.locationManager?.authorizationStatus == .notDetermined { app.locationManager?.requestWhenInUseAuthorization() }
            else { app.locationManager?.requestLocation() }
        }
        app.applyState()
    }
    @objc func startChanged(_ p: NSDatePicker) {
        let c = Calendar.current.dateComponents([.hour, .minute], from: p.dateValue)
        app.scheduleStartMinutes = (c.hour ?? 19) * 60 + (c.minute ?? 0)
        app.persistSettings(); app.applyState()
    }
    @objc func endChanged(_ p: NSDatePicker) {
        let c = Calendar.current.dateComponents([.hour, .minute], from: p.dateValue)
        app.scheduleEndMinutes = (c.hour ?? 7) * 60 + (c.minute ?? 0)
        app.persistSettings(); app.applyState()
    }
    @objc func breaksChanged(_ p: NSPopUpButton) {
        app.breakIntervalMinutes = [0, 20, 30, 60][p.indexOfSelectedItem]
        app.persistSettings()
        if app.breakIntervalMinutes > 0 {
            UNUserNotificationCenter.current().requestAuthorization(options: [.alert, .sound]) { _, _ in }
        }
    }
    @objc func quit(_ sender: Any) { NSApplication.shared.terminate(nil) }
}

// MARK: - Self test (run with `Lumen --self-test`)

func meanAbsDiff(_ a: [Float], _ b: [Float]) -> Double {
    guard a.count == b.count, !a.isEmpty else { return 1 }
    var sum = 0.0
    for i in 0..<a.count { sum += abs(Double(a[i]) - Double(b[i])) }
    return sum / Double(a.count)
}

func runSelfTests() -> Int {
    var failures: [String] = []
    func check(_ cond: Bool, _ name: String) {
        if cond { print("PASS \(name)") } else { failures.append(name); print("FAIL \(name)") }
    }

    // Kelvin: reference constants, normalized at 6500K.
    let k6500 = kelvinFactors(6500)
    check(abs(k6500.r - 1) < 0.001 && abs(k6500.g - green6500) < 0.001 && abs(k6500.b - blue6500) < 0.001,
          "kelvin 6500 matches reference constants (r=\(k6500.r) g=\(k6500.g) b=\(k6500.b))")
    var allFinite = true
    for k in stride(from: 2700.0, through: 6500.0, by: 100) {
        let f = kelvinFactors(k)
        if !(f.r.isFinite && f.g.isFinite && f.b.isFinite) || min(f.r, f.g, f.b) < 0 || max(f.r, f.g, f.b) > 1 { allFinite = false }
    }
    check(allFinite, "kelvin finite in 0...1 across 2700...6500K")
    let k3000 = kelvinFactors(3000)
    check(k3000.r == 1.0 && k3000.g > 0.5 && k3000.g < 0.8 && k3000.b > 0.3 && k3000.b < 0.55,
          "kelvin 3000 warm ordering (r=\(k3000.r) g=\(k3000.g) b=\(k3000.b))")

    // Presets: reference table checks.
    let tables = builtInPresets.map { ($0.id, buildTransferTable($0.state)) }
    let byId = Dictionary(uniqueKeysWithValues: tables.map { ($0.0, $0.1) })
    check(builtInPresets.count == 12, "12 built-in presets (\(builtInPresets.count))")
    var tableOK = true
    for (_, t) in tables {
        for v in t.red + t.green + t.blue where !(v.isFinite) || v < 0 || v > 1 { tableOK = false }
    }
    check(tableOK, "all preset tables finite in 0...1")
    for i in 0..<tables.count {
        for j in (i + 1)..<tables.count {
            let d = (meanAbsDiff(tables[i].1.red, tables[j].1.red)
                   + meanAbsDiff(tables[i].1.green, tables[j].1.green)
                   + meanAbsDiff(tables[i].1.blue, tables[j].1.blue)) / 3.0
            if d < 0.005 { failures.append("presets too similar: \(tables[i].0) vs \(tables[j].0) (\(d))") }
        }
    }
    check(!failures.contains { $0.contains("too similar") }, "preset tables pairwise distinct")

    // White points match the reference calculation.
    func approx(_ v: Double, _ e: Double, _ tol: Double = 0.005) -> Bool { abs(v - e) <= tol }
    if let t = byId["warmRose"] {
        check(approx(Double(t.red[255]), 0.920) && approx(Double(t.green[255]), 0.480) && approx(Double(t.blue[255]), 0.400),
              "Warm Rose white point = 0.920,0.480,0.400 (got \(t.red[255]),\(t.green[255]),\(t.blue[255]))")
    }
    if let t = byId["lowBlue"] {
        check(approx(Double(t.red[255]), 0.970) && approx(Double(t.green[255]), 0.970) && approx(Double(t.blue[255]), 0.580),
              "Low Blue white point = 0.970,0.970,0.580 (got \(t.red[255]),\(t.green[255]),\(t.blue[255]))")
    }
    if let t = byId["greenBand"] {
        check(approx(Double(t.red[255]), 0.085) && approx(Double(t.green[255]), 0.723) && approx(Double(t.blue[255]), 0.077),
              "Green Band white point = 0.085,0.723,0.077 (got \(t.red[255]),\(t.green[255]),\(t.blue[255]))")
    }
    if let t = byId["epaper"] {
        check(approx(Double(t.red[255]), 0.871) && approx(Double(t.green[255]), 0.871) && approx(Double(t.blue[255]), 0.871),
              "E-Paper white point neutral 0.871 (got \(t.red[255]),\(t.green[255]),\(t.blue[255]))")
    }
    if let t = byId["migrainePrecision"] {
        check(approx(Double(t.red[255]), 0.524, 0.01) && approx(Double(t.green[255]), 0.537, 0.01) && approx(Double(t.blue[255]), 0.265, 0.01),
              "Migraine Precision white point = 0.524,0.537,0.265 (got \(t.red[255]),\(t.green[255]),\(t.blue[255]))")
    }
    let epaperPreset = builtInPresets.first { $0.id == "epaper" }
    check(epaperPreset?.state.isGrayscale == true, "E-Paper sets isGrayscale")

    // Live display path: apply a table, read it back, restore, read back again.
    let display = CGMainDisplayID()
    var orig = ([Float](repeating: 0, count: 1024), [Float](repeating: 0, count: 1024), [Float](repeating: 0, count: 1024))
    var size: UInt32 = 0
    let got = CGGetDisplayTransferByTable(display, 1024, &orig.0, &orig.1, &orig.2, &size)
    if got != .success || size == 0 {
        print("SKIP display transfer tests (no capturable display)")
    } else {
        print("PASS capture current display table (size=\(size))")
        let n = Int(size)
        let applied = buildTransferTable(builtInPresets.first { $0.id == "epaper" }!.state)
        let set = CGSetDisplayTransferByTable(display, 256, applied.red, applied.green, applied.blue)
        check(set == .success, "apply E-Paper table")
        var back = ([Float](repeating: 0, count: n), [Float](repeating: 0, count: n), [Float](repeating: 0, count: n))
        var backSize: UInt32 = 0
        let gotBack = CGGetDisplayTransferByTable(display, UInt32(n), &back.0, &back.1, &back.2, &backSize)
        if gotBack == .success {
            let step = max(1, n / 256)
            let idxs = Swift.stride(from: 0, to: n, by: step).map { $0 }
            let dB = meanAbsDiff(idxs.map { back.0[$0] }, applied.red)
            let dG = meanAbsDiff(idxs.map { back.1[$0] }, applied.green)
            let dR = meanAbsDiff(idxs.map { back.2[$0] }, applied.blue)
            check(max(dB, dG, dR) < 0.03, "read-back matches applied table (max mean diff \(String(format: "%.4f", max(dB, dG, dR))))")
        } else {
            print("WARN read-back unsupported; skipping table comparison")
        }
        let restore = CGSetDisplayTransferByTable(display, UInt32(n), Array(orig.0[0..<n]), Array(orig.1[0..<n]), Array(orig.2[0..<n]))
        check(restore == .success, "restore captured table")
        var after = ([Float](repeating: 0, count: n), [Float](repeating: 0, count: n), [Float](repeating: 0, count: n))
        var afterSize: UInt32 = 0
        if CGGetDisplayTransferByTable(display, UInt32(n), &after.0, &after.1, &after.2, &afterSize) == .success {
            let d0 = meanAbsDiff(Array(after.0[0..<n]), Array(orig.0[0..<n]))
            let d1 = meanAbsDiff(Array(after.1[0..<n]), Array(orig.1[0..<n]))
            let d2 = meanAbsDiff(Array(after.2[0..<n]), Array(orig.2[0..<n]))
            check(max(d0, d1, d2) < 0.01, "display back to original (max mean diff \(String(format: "%.4f", max(d0, d1, d2))))")
        }
    }

    // UI: real view hierarchy lays out, contains controls, renders non-blank,
    // and clicking the E-Paper preset routes through the real action path.
    let delegate = AppDelegate()
    delegate.suppressGrayscale = true
    let vc = ContentViewController(delegate: delegate)
    _ = vc.view
    vc.view.frame = NSRect(x: 0, y: 0, width: 420, height: 600)
    vc.view.layoutSubtreeIfNeeded()
    var buttons: [NSButton] = [], sliderViews: [NSSlider] = []
    func walk(_ v: NSView) {
        if let b = v as? NSButton { buttons.append(b) }
        if let s = v as? NSSlider { sliderViews.append(s) }
        for sub in v.subviews { walk(sub) }
    }
    walk(vc.view)
    check(buttons.count >= 18, "popover has buttons (\(buttons.count))")
    check(sliderViews.count == 9, "popover has 9 sliders (\(sliderViews.count))")
    let doc = (vc.view as? NSScrollView)?.documentView
    check(doc != nil && doc!.frame.height > 400, "content lays out tall (\(doc?.frame.height ?? 0))")
    if let rep = vc.view.bitmapImageRepForCachingDisplay(in: vc.view.bounds) {
        vc.view.cacheDisplay(in: vc.view.bounds, to: rep)
        if let png = rep.representation(using: .png, properties: [:]) {
            // Unique name so a pre-planted symlink at a predictable path can't redirect the write.
            let url = FileManager.default.temporaryDirectory
                .appendingPathComponent("lumen-popover-test-\(UUID().uuidString).png")
            try? png.write(to: url)
            check(png.count > 5000, "popover render saved (\(png.count) bytes, \(url.path))")
            var samples: [Double] = []
            for x in stride(from: 10, to: Int(vc.view.bounds.width) - 10, by: 24) {
                for y in stride(from: 10, to: Int(vc.view.bounds.height) - 10, by: 24) {
                    if let c = rep.colorAt(x: x, y: y) {
                        var r: CGFloat = 0, g: CGFloat = 0, b: CGFloat = 0, a: CGFloat = 0
                        c.getRed(&r, green: &g, blue: &b, alpha: &a)
                        samples.append(r + g + b)
                    }
                }
            }
            let uniq = Set(samples.map { ($0 * 1000).rounded() })
            let meanV = samples.reduce(0.0, +) / Double(max(1, samples.count))
            let variance = samples.reduce(0.0) { $0 + ($1 - meanV) * ($1 - meanV) } / Double(max(1, samples.count))
            check(uniq.count > 3 || variance > 0.001, "render has visible content (\(uniq.count) distinct levels, variance \(String(format: "%.5f", variance)))")
        }
    }
    if let epaperBtn = buttons.first(where: { $0.identifier?.rawValue == "E-Paper" }) {
        epaperBtn.performClick(nil)
        check(delegate.state.presetName == "E-Paper" && delegate.state.enabled && delegate.state.isGrayscale,
              "clicking E-Paper applies preset with grayscale flag")
        let t = buildTransferTable(delegate.state)
        check(abs(Double(t.red[255]) - Double(t.green[255])) < 0.001 && abs(Double(t.green[255]) - Double(t.blue[255])) < 0.001,
              "E-Paper table is neutral (r=\(t.red[255]) g=\(t.green[255]) b=\(t.blue[255]))")
        delegate.engine.restore()
    } else {
        failures.append("E-Paper button not found in view")
    }

    print(failures.isEmpty ? "SELF-TEST OK" : "SELF-TEST FAILED: \(failures.count) failure(s)")
    return failures.count
}

if CommandLine.arguments.contains("--self-test") {
    exit(Int32(runSelfTests()))
}

let app = NSApplication.shared
let delegate = AppDelegate()
app.delegate = delegate
app.run()
