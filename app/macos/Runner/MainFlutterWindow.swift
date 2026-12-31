import AVFoundation
import Cocoa
import DiskArbitration
import FlutterMacOS
import IOKit
import IOKit.serial

class MainFlutterWindow: NSWindow {
  override func awakeFromNib() {
    let flutterViewController = FlutterViewController()
    let windowFrame = self.frame
    self.contentViewController = flutterViewController
    self.setFrame(windowFrame, display: true)

    // A desktop window: 1440 x 900 the first time (most of a smaller screen), centred, so the
    // tabs go down the side rail (1000 wide or more); after that wherever and however big it
    // was last left (the frame saved under the name below). Never so small the layout breaks.
    // setFrame, not setContentSize: with Flutter's view controller in the window, a content
    // size set here does not hold.
    let autosave = "OUI SPY"
    if UserDefaults.standard.string(forKey: "NSWindow Frame \(autosave)") == nil {
      let visible = self.screen?.visibleFrame ?? NSScreen.main?.visibleFrame ?? NSRect(x: 0, y: 0, width: 1440, height: 900)
      let content = NSRect(x: 0, y: 0, width: min(1440, visible.width * 0.92), height: min(900, visible.height * 0.92))
      self.setFrame(self.frameRect(forContentRect: content), display: true)
      self.center()
    }
    self.contentMinSize = NSSize(width: 760, height: 560)
    self.tabbingMode = .disallowed
    _ = self.setFrameAutosaveName(autosave)

    RegisterGeneratedPlugins(registry: flutterViewController)
    SerialPorts.register(flutterViewController.engine.binaryMessenger) // Board on USB's port list
    Desk.register(flutterViewController.engine.binaryMessenger, window: self) // keep-awake, full screen
    TalkAudio.shared.register(flutterViewController.engine.binaryMessenger) // TALK's speaker and microphone
    DockBadge.register(flutterViewController.engine.binaryMessenger) // the alerts not yet seen, on the Dock icon
    Cards.register(flutterViewController.engine.binaryMessenger, window: self) // SD cards for the map maker

    super.awakeFromNib()
  }
}

/// The app's own asks of the Mac (lib/data/desk.dart, desk_keep.dart), channel ouispy/desk:
/// - keep {level}: 0 nothing held; 1 the app not napped (App Nap would slow its timers while a
///   board is linked and the window is hidden); 2 the Mac not put to sleep when idle either
///   (wardriving). As a phone's foreground service keeps its app running.
/// - fullScreen {on}: the window fills the screen, or comes back (FPV's full-screen picture).
enum Desk {
  static var activity: NSObjectProtocol?

  static func register(_ messenger: FlutterBinaryMessenger, window: NSWindow) {
    let channel = FlutterMethodChannel(name: "ouispy/desk", binaryMessenger: messenger)
    channel.setMethodCallHandler { [weak window] call, result in
      let args = call.arguments as? [String: Any] ?? [:]
      switch call.method {
      case "keep":
        let level = args["level"] as? Int ?? 0
        if let a = activity {
          ProcessInfo.processInfo.endActivity(a)
          activity = nil
        }
        if level > 0 {
          let options: ProcessInfo.ActivityOptions = level >= 2 ? .userInitiated : .userInitiatedAllowingIdleSystemSleep
          activity = ProcessInfo.processInfo.beginActivity(options: options, reason: args["why"] as? String ?? "OUI SPY")
        }
        result(nil)
      case "fullScreen":
        let on = args["on"] as? Bool ?? false
        if let w = window, w.styleMask.contains(.fullScreen) != on { w.toggleFullScreen(nil) }
        result(nil)
      default:
        result(FlutterMethodNotImplemented)
      }
    }
  }
}

/// The alerts not yet seen on the app's Dock icon, the number the header's moon wears
/// (lib/data/alerts.dart AppBadge), channel ouispy/badge: set {n}, 0 takes it off. The Dock draws
/// it red; System Settings, Notifications, OUI SPY, Badge application icon can hide it.
enum DockBadge {
  static func register(_ messenger: FlutterBinaryMessenger) {
    let channel = FlutterMethodChannel(name: "ouispy/badge", binaryMessenger: messenger)
    channel.setMethodCallHandler { call, result in
      guard call.method == "set" else { return result(FlutterMethodNotImplemented) }
      let n = (call.arguments as? [String: Any])?["n"] as? Int ?? 0
      NSApp.dockTile.badgeLabel = n > 0 ? "\(n)" : nil
      result(nil)
    }
  }
}

/// The SD cards in the Mac's reader, for the map maker (lib/data/sd_card.dart MacCards), channel
/// ouispy/cards:
/// - list: every volume but the Mac's own: {path, name, fs, desc, free, total, readOnly, removable,
///   ejectable, image (a disk image), gpt (laid out with a GUID partition map), locked (by the switch on
///   the card), disk and diskSize (the whole disk it is on: disk4)}, and each card the Mac has opened
///   nothing of: {path "", disk, diskSize, removable, readOnly, locked}. What is a card, and one a Recon
///   reads, is worked out in Dart. Nothing in the volumes is opened.
/// - pick: the open panel, for a folder: {path, name} and, of the volume it is on, {root, volume} and
///   the rest of the above; nothing when it was closed.
/// - eject {path}: the whole card let go, safe to take out; the reason when that did not work.
/// - format {disk, size}: that card made FAT32 for a Recon, with nothing on it. An error's code is one the
///   app knows: gone, locked, busy, other.
enum Cards {
  static func register(_ messenger: FlutterBinaryMessenger, window: NSWindow) {
    let channel = FlutterMethodChannel(name: "ouispy/cards", binaryMessenger: messenger)
    channel.setMethodCallHandler { [weak window] call, result in
      let path = (call.arguments as? [String: Any])?["path"] as? String ?? ""
      switch call.method {
      case "list":
        // off the main thread: a card that is slow to answer holds up nothing
        DispatchQueue.global(qos: .userInitiated).async {
          let l = list()
          DispatchQueue.main.async { result(l) }
        }
      case "pick":
        let p = NSOpenPanel()
        p.canChooseDirectories = true
        p.canChooseFiles = false
        p.canCreateDirectories = true
        p.message = "Pick the card, or any folder to copy to a card later."
        p.prompt = "Choose"
        let done: (NSApplication.ModalResponse) -> Void = { r in
          guard r == .OK, let url = p.url else { return result(nil) }
          result(folder(url))
        }
        if let w = window { p.beginSheetModal(for: w, completionHandler: done) } else { p.begin(completionHandler: done) }
      case "eject":
        FileManager.default.unmountVolume(at: URL(fileURLWithPath: path), options: [.allPartitionsAndEjectDisk, .withoutUI]) { e in
          DispatchQueue.main.async { result(e?.localizedDescription) }
        }
      case "format":
        let a = call.arguments as? [String: Any] ?? [:]
        DispatchQueue.global(qos: .userInitiated).async {
          let no = format(a["disk"] as? String ?? "", size: a["size"] as? Int ?? 0, image: a["image"] as? Bool ?? false)
          DispatchQueue.main.async { result(no) }
        }
      default:
        result(FlutterMethodNotImplemented)
      }
    }
  }

  private static let keys: Set<URLResourceKey> = [
    .volumeNameKey, .volumeLocalizedFormatDescriptionKey, .volumeAvailableCapacityKey, .volumeTotalCapacityKey,
    .volumeIsReadOnlyKey, .volumeIsRemovableKey, .volumeIsEjectableKey, .volumeIsLocalKey,
  ]

  private static func list() -> [[String: Any]] {
    let all = FileManager.default.mountedVolumeURLs(includingResourceValuesForKeys: Array(keys), options: [.skipHiddenVolumes]) ?? []
    let rows = all.filter { $0.path != "/" }.compactMap { volume($0) }
    return rows + unopened(Set(rows.compactMap { $0["disk"] as? String }))
  }

  // the cards with nothing opened on them, and since when: one just put in is that for a moment
  private static var bare: [String: Date] = [:]

  /// The cards the Mac has opened nothing of, new ones or made for something else. [known]: the others.
  private static func unopened(_ known: Set<String>) -> [[String: Any]] {
    let want = IOServiceMatching("IOMedia") as NSMutableDictionary
    want["IOPropertyMatch"] = ["Whole": true, "Removable": true]
    var found: io_iterator_t = 0
    guard let session = DASessionCreate(kCFAllocatorDefault), IOServiceGetMatchingServices(kIOMainPortDefault, want, &found) == KERN_SUCCESS else { return [] }
    defer { IOObjectRelease(found) }
    var rows: [[String: Any]] = [], now: [String: Date] = [:]
    while case let one = IOIteratorNext(found), one != 0 {
      defer { IOObjectRelease(one) }
      guard let name = IORegistryEntryCreateCFProperty(one, "BSD Name" as CFString, kCFAllocatorDefault, 0)?.takeRetainedValue() as? String,
        !known.contains(name), let disk = DADiskCreateFromBSDName(kCFAllocatorDefault, session, name), medium(disk, session) == name,
        let d = DADiskCopyDescription(disk) as? [CFString: Any], isCard(d), let size = d[kDADiskDescriptionMediaSizeKey] as? Int, size > 0
      else { continue }
      now[name] = bare[name] ?? Date()
      if now[name]!.timeIntervalSinceNow < -4 {
        let locked = d[kDADiskDescriptionMediaWritableKey] as? Bool == false
        rows.append(["path": "", "disk": name, "diskSize": size, "removable": true, "image": isImage(d), "readOnly": locked, "locked": locked])
      }
    }
    bare = now
    return rows
  }

  /// A whole disk whose medium comes out of its reader: no drive, no CD.
  private static func isCard(_ d: [CFString: Any]) -> Bool {
    d[kDADiskDescriptionMediaWholeKey] as? Bool == true && d[kDADiskDescriptionMediaRemovableKey] as? Bool == true
      && d[kDADiskDescriptionMediaKindKey] as? String == "IOMedia"
  }

  private static func isImage(_ d: [CFString: Any]) -> Bool {
    d[kDADiskDescriptionDeviceModelKey] as? String == "Disk Image" || d[kDADiskDescriptionDeviceProtocolKey] as? String == "Virtual Interface"
  }

  /// The disk that [disk] is on, the medium itself (disk4): what is in an APFS part has a disk of its own,
  /// laid over that one.
  private static func medium(_ disk: DADisk, _ session: DASession) -> String? {
    var name: String?
    var at = DADiskCopyIOMedia(disk)
    while at != 0 {
      if IOObjectConformsTo(at, "IOMedia") != 0, IORegistryEntryCreateCFProperty(at, "Whole" as CFString, kCFAllocatorDefault, 0)?.takeRetainedValue() as? Bool == true {
        name = IORegistryEntryCreateCFProperty(at, "BSD Name" as CFString, kCFAllocatorDefault, 0)?.takeRetainedValue() as? String ?? name
      }
      var up: io_registry_entry_t = 0
      let more = IORegistryEntryGetParentEntry(at, kIOServicePlane, &up) == KERN_SUCCESS
      IOObjectRelease(at)
      at = more ? up : 0
    }
    return name
  }

  /// The card [name] (disk4) formatted as a Recon reads it: FAT32, on the older kind of partition map, all
  /// of it, named RECON. It has to be the one that was asked about still: a card, of that size.
  private static func format(_ name: String, size: Int, image: Bool) -> FlutterError? {
    guard let session = DASessionCreate(kCFAllocatorDefault), let disk = DADiskCreateFromBSDName(kCFAllocatorDefault, session, name), medium(disk, session) == name,
      let d = DADiskCopyDescription(disk) as? [CFString: Any], isCard(d), d[kDADiskDescriptionMediaSizeKey] as? Int == size, size > 0, image || !isImage(d)
    else { return FlutterError(code: "gone", message: "the card is not there any more", details: nil) }
    if d[kDADiskDescriptionMediaWritableKey] as? Bool == false { return FlutterError(code: "locked", message: "the card is locked", details: nil) }
    let p = Process(), said = Pipe()
    p.executableURL = URL(fileURLWithPath: "/usr/sbin/diskutil")
    p.arguments = ["eraseDisk", "FAT32", "RECON", "MBRFormat", name]
    p.standardOutput = said
    p.standardError = said
    do { try p.run() } catch { return FlutterError(code: "other", message: error.localizedDescription, details: nil) }
    let words = String(decoding: said.fileHandleForReading.readDataToEndOfFile(), as: UTF8.self)
    p.waitUntilExit()
    if p.terminationStatus == 0 { return nil }
    if words.contains("Couldn't unmount") || words.contains("-69888") {
      return FlutterError(code: "busy", message: "something has the card open", details: nil)
    }
    // "Error: -69877: Couldn't open device"
    let why = words.split(separator: "\n").last.map { $0.replacingOccurrences(of: "^Error: (-?[0-9]+: )?", with: "", options: .regularExpression) }
    return FlutterError(code: "other", message: why ?? "the Mac did not format it", details: nil)
  }

  private static func folder(_ url: URL) -> [String: Any] {
    let root = (try? url.resourceValues(forKeys: [.volumeURLKey]))?.volume ?? URL(fileURLWithPath: "/")
    var row = volume(root) ?? [:]
    row["volume"] = row["name"]
    row["root"] = root.path
    row["path"] = url.path
    row["name"] = FileManager.default.displayName(atPath: url.path)
    return row
  }

  private static func volume(_ url: URL) -> [String: Any]? {
    guard let v = try? url.resourceValues(forKeys: keys), v.volumeIsLocal ?? true else { return nil }
    var fs = statfs()
    guard statfs(url.path, &fs) == 0 else { return nil }
    let type = withUnsafeBytes(of: fs.f_fstypename) { String(decoding: $0.prefix(while: { $0 != 0 }), as: UTF8.self) }
    var row: [String: Any] = [
      "path": url.path, "name": v.volumeName ?? url.lastPathComponent, "fs": type,
      "desc": v.volumeLocalizedFormatDescription ?? "", "readOnly": v.volumeIsReadOnly ?? false,
      "removable": v.volumeIsRemovable ?? false, "ejectable": v.volumeIsEjectable ?? false,
    ]
    if let n = v.volumeAvailableCapacity { row["free"] = n }
    if let n = v.volumeTotalCapacity { row["total"] = n }
    // what the disk under it is: a disk image is no card, and how it is laid out matters to a Recon
    if let session = DASessionCreate(kCFAllocatorDefault), let disk = DADiskCreateFromVolumePath(kCFAllocatorDefault, session, url as CFURL) {
      let d = DADiskCopyDescription(disk) as? [CFString: Any] ?? [:]
      row["image"] = isImage(d)
      if let name = medium(disk, session), let whole = DADiskCreateFromBSDName(kCFAllocatorDefault, session, name), let w = DADiskCopyDescription(whole) as? [CFString: Any] {
        row["gpt"] = w[kDADiskDescriptionMediaContentKey] as? String == "GUID_partition_scheme"
        row["locked"] = w[kDADiskDescriptionMediaWritableKey] as? Bool == false
        row["disk"] = name
        row["diskSize"] = w[kDADiskDescriptionMediaSizeKey] as? Int
      }
    }
    return row
  }
}

/// The Mac's serial ports for the app's Board on USB (lib/data/mac_serial_port.dart): each
/// port's callout device (/dev/cu.*) with its USB vendor and product IDs, serial number (an
/// ESP32's MAC) and product name, read from IOKit. Listing opens nothing; the port itself is
/// opened, read and written from Dart.
enum SerialPorts {
  static func register(_ messenger: FlutterBinaryMessenger) {
    let channel = FlutterMethodChannel(name: "ouispy/serial", binaryMessenger: messenger)
    channel.setMethodCallHandler { call, result in
      switch call.method {
      case "list": result(list())
      default: result(FlutterMethodNotImplemented)
      }
    }
  }

  static func list() -> [[String: Any]] {
    var out: [[String: Any]] = []
    guard let match = IOServiceMatching(kIOSerialBSDServiceValue) else { return out }
    var iter: io_iterator_t = 0
    guard IOServiceGetMatchingServices(kIOMainPortDefault, match, &iter) == KERN_SUCCESS else { return out }
    defer { IOObjectRelease(iter) }
    while true {
      let s = IOIteratorNext(iter)
      if s == 0 { break }
      defer { IOObjectRelease(s) }
      guard let path = IORegistryEntryCreateCFProperty(s, kIOCalloutDeviceKey as CFString, kCFAllocatorDefault, 0)?
        .takeRetainedValue() as? String
      else { continue }
      // the USB device's own properties, on a parent of the serial service
      func up(_ key: String) -> Any? {
        IORegistryEntrySearchCFProperty(
          s, kIOServicePlane, key as CFString, kCFAllocatorDefault,
          IOOptionBits(kIORegistryIterateRecursively | kIORegistryIterateParents))
      }
      var row: [String: Any] = ["path": path]
      if let v = up("idVendor") as? Int { row["vid"] = v }
      if let p = up("idProduct") as? Int { row["pid"] = p }
      if let n = (up("USB Serial Number") ?? up("kUSBSerialNumberString")) as? String { row["serial"] = n }
      if let n = (up("USB Product Name") ?? up("kUSBProductString")) as? String { row["product"] = n }
      out.append(row)
    }
    return out
  }
}

/// TALK's speaker and microphone on the Mac (lib/data/talk_audio.dart), mono 16-bit at the rate
/// the app asks (16 kHz; 8 kHz when it says none), with no audio package in the app. Channel
/// ouispy/talk:
/// - playStart {rate}: an AVAudioEngine with a player node fed mono at that rate (its mixer
///   resamples to the output); started again when the output changes (headphones in or out)
/// - play {pcm}: samples scheduled after the ones before (int16 little-endian); answers the ms
///   still queued. With nothing scheduled the node is silent, and the next buffer plays at once.
/// - playStop: the engine stopped, what was scheduled dropped
/// - micStart {rate} / micStop: a second engine's input, tapped and converted to mono int16 at it,
///   each piece to ouispy/talk/mic on the main thread (asked permission for first)
/// - micPermission {ask}: the microphone's permission (asked once when [ask])
final class TalkAudio: NSObject, FlutterStreamHandler {
  static let shared = TalkAudio()
  private var sink: FlutterEventSink?

  // the speaker
  private var out: AVAudioEngine?
  private var player: AVAudioPlayerNode?
  private var playRate: Double = 8000
  private var fmt = AVAudioFormat(standardFormatWithSampleRate: 8000, channels: 1)!
  private let lock = NSLock()
  private var pending = 0 // samples scheduled and not played yet
  private var gen = 0 // the player's run: a stopped one's buffers no longer count
  private var change: NSObjectProtocol?

  // the microphone
  private var input: AVAudioEngine?

  func register(_ messenger: FlutterBinaryMessenger) {
    let channel = FlutterMethodChannel(name: "ouispy/talk", binaryMessenger: messenger)
    channel.setMethodCallHandler { [weak self] call, result in
      guard let self else { return result(FlutterMethodNotImplemented) }
      let args = call.arguments as? [String: Any] ?? [:]
      switch call.method {
      case "playStart": result(self.playStart(rate: args["rate"] as? Int ?? 8000))
      case "play":
        let d = (args["pcm"] as? FlutterStandardTypedData)?.data ?? Data()
        result(self.play(d))
      case "playStop":
        self.playStop()
        result(nil)
      case "micPermission": self.permission(ask: args["ask"] as? Bool ?? true) { result($0) }
      case "micStart":
        let rate = args["rate"] as? Int ?? 8000
        self.permission(ask: true) { ok in result(ok && self.micStart(rate: rate)) }
      case "micStop":
        self.micStop()
        result(nil)
      default: result(FlutterMethodNotImplemented)
      }
    }
    FlutterEventChannel(name: "ouispy/talk/mic", binaryMessenger: messenger).setStreamHandler(self)
  }

  func onListen(withArguments arguments: Any?, eventSink events: @escaping FlutterEventSink) -> FlutterError? {
    sink = events
    return nil
  }

  func onCancel(withArguments arguments: Any?) -> FlutterError? {
    sink = nil
    return nil
  }

  // ------------------------------------------------------------ the speaker

  private func playStart(rate: Int) -> Bool {
    if out != nil && Double(rate) == playRate { return true }
    if out != nil { playStop() } // (another rate: made again)
    guard rate > 0, let f = AVAudioFormat(standardFormatWithSampleRate: Double(rate), channels: 1) else { return false }
    playRate = Double(rate)
    fmt = f
    let e = AVAudioEngine()
    let p = AVAudioPlayerNode()
    e.attach(p)
    e.connect(p, to: e.mainMixerNode, format: fmt)
    do {
      e.prepare()
      try e.start()
    } catch {
      return false
    }
    p.play()
    out = e
    player = p
    setPending(0)
    // another output (headphones in or out, a display's speakers): the engine stops; it goes on
    change = NotificationCenter.default.addObserver(forName: .AVAudioEngineConfigurationChange, object: e, queue: .main) { [weak self] _ in
      guard let self, let e = self.out, let p = self.player else { return }
      self.setPending(0)
      if !e.isRunning { try? e.start() }
      p.play()
    }
    return true
  }

  private func setPending(_ n: Int) {
    lock.lock()
    pending = n
    gen += 1
    lock.unlock()
  }

  private func queuedMs() -> Int {
    lock.lock()
    defer { lock.unlock() }
    return max(0, pending) * 1000 / Int(playRate)
  }

  private func play(_ d: Data) -> Int {
    guard let e = out, let p = player else { return 0 }
    let n = d.count / 2
    guard n > 0, let buf = AVAudioPCMBuffer(pcmFormat: fmt, frameCapacity: AVAudioFrameCount(n)), let f = buf.floatChannelData?[0] else {
      return queuedMs()
    }
    buf.frameLength = AVAudioFrameCount(n)
    d.withUnsafeBytes { (raw: UnsafeRawBufferPointer) in
      for i in 0..<n {
        let v = Int16(bitPattern: UInt16(raw[2 * i]) | UInt16(raw[2 * i + 1]) << 8)
        f[i] = Float(v) / 32768
      }
    }
    if !e.isRunning {
      try? e.start()
      p.play()
    }
    lock.lock()
    pending += n
    let g = gen
    lock.unlock()
    p.scheduleBuffer(buf, completionCallbackType: .dataConsumed) { [weak self] _ in
      guard let self else { return }
      self.lock.lock()
      if self.gen == g { self.pending -= n }
      self.lock.unlock()
    }
    return queuedMs()
  }

  private func playStop() {
    if let c = change { NotificationCenter.default.removeObserver(c) }
    change = nil
    player?.stop()
    out?.stop()
    player = nil
    out = nil
    setPending(0)
  }

  // ------------------------------------------------------------ the microphone

  private func permission(ask: Bool, _ done: @escaping (Bool) -> Void) {
    switch AVCaptureDevice.authorizationStatus(for: .audio) {
    case .authorized: done(true)
    case .notDetermined where ask:
      AVCaptureDevice.requestAccess(for: .audio) { ok in DispatchQueue.main.async { done(ok) } }
    default: done(false)
    }
  }

  private var micRate: Double = 8000

  private func micStart(rate: Int) -> Bool {
    if input != nil && Double(rate) == micRate { return true }
    if input != nil { micStop() } // (another rate: made again)
    guard rate > 0 else { return false }
    micRate = Double(rate)
    let e = AVAudioEngine()
    let node = e.inputNode
    let inFmt = node.outputFormat(forBus: 0)
    guard inFmt.sampleRate > 0, inFmt.channelCount > 0,
      let outFmt = AVAudioFormat(commonFormat: .pcmFormatInt16, sampleRate: micRate, channels: 1, interleaved: true),
      let conv = AVAudioConverter(from: inFmt, to: outFmt)
    else { return false }
    conv.downmix = true // every channel the input has, into one
    node.installTap(onBus: 0, bufferSize: 1024, format: inFmt) { [weak self] buf, _ in
      self?.convert(buf, conv, outFmt)
    }
    do {
      e.prepare()
      try e.start()
    } catch {
      node.removeTap(onBus: 0)
      return false
    }
    input = e
    return true
  }

  private func convert(_ buf: AVAudioPCMBuffer, _ conv: AVAudioConverter, _ outFmt: AVAudioFormat) {
    let cap = AVAudioFrameCount(Double(buf.frameLength) * outFmt.sampleRate / buf.format.sampleRate) + 64
    guard let o = AVAudioPCMBuffer(pcmFormat: outFmt, frameCapacity: cap) else { return }
    var fed = false
    var err: NSError?
    let st = conv.convert(to: o, error: &err) { _, status in
      if fed {
        status.pointee = .noDataNow // the next tap's buffer comes later: the converter keeps its state
        return nil
      }
      fed = true
      status.pointee = .haveData
      return buf
    }
    guard st != .error, o.frameLength > 0, let s = o.int16ChannelData?[0] else { return }
    let data = Data(bytes: s, count: Int(o.frameLength) * 2)
    DispatchQueue.main.async { [weak self] in
      guard let self, self.input != nil else { return }
      self.sink?(FlutterStandardTypedData(bytes: data))
    }
  }

  private func micStop() {
    guard let e = input else { return }
    e.inputNode.removeTap(onBus: 0)
    e.stop()
    input = nil
  }
}
