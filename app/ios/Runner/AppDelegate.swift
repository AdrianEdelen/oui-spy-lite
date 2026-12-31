import AVFoundation
import Flutter
import UIKit
import UserNotifications

@main
@objc class AppDelegate: FlutterAppDelegate, FlutterImplicitEngineDelegate {
  override func application(
    _ application: UIApplication,
    didFinishLaunchingWithOptions launchOptions: [UIApplication.LaunchOptionsKey: Any]?
  ) -> Bool {
    // the app's alerts shown and sounded while it is on screen too (lib/data/sounds.dart): iOS asks
    // the notification centre's delegate, this, which hands them to flutter_local_notifications
    UNUserNotificationCenter.current().delegate = self as? UNUserNotificationCenterDelegate
    return super.application(application, didFinishLaunchingWithOptions: launchOptions)
  }

  func didInitializeImplicitFlutterEngine(_ engineBridge: FlutterImplicitEngineBridge) {
    GeneratedPluginRegistrant.register(with: engineBridge.pluginRegistry)
    let messenger = engineBridge.applicationRegistrar.messenger()
    TalkAudio.shared.register(messenger) // TALK's speaker and microphone (lib/data/talk_audio.dart)
    Haptics.register(messenger) // the hunt's pulse, felt (lib/data/fox_buzz.dart)
    IconBadge.register(messenger) // the alerts not yet seen, on the app's icon (lib/data/alerts.dart)
  }
}

/// The alerts not yet seen on the app's home-screen icon, the number the header's moon wears
/// (lib/data/alerts.dart AppBadge), channel ouispy/badge: set {n}, 0 takes it off. iOS draws it
/// red, once the person has let the app's notifications badge its icon (asked at the first
/// launch with the rest of the notification permission).
enum IconBadge {
  static func register(_ messenger: FlutterBinaryMessenger) {
    let channel = FlutterMethodChannel(name: "ouispy/badge", binaryMessenger: messenger)
    channel.setMethodCallHandler { call, result in
      guard call.method == "set" else { return result(FlutterMethodNotImplemented) }
      let n = max((call.arguments as? [String: Any])?["n"] as? Int ?? 0, 0)
      if #available(iOS 16.0, *) {
        UNUserNotificationCenter.current().setBadgeCount(n) { _ in }
      } else {
        UIApplication.shared.applicationIconBadgeNumber = n
      }
      result(nil)
    }
  }
}

/// The hunt's pulse on an iPhone (lib/data/fox_buzz.dart), on the channel Android's vibrator
/// answers (ouispy/perm): an iPhone gives an app no vibrator, only its haptic taps, so each beat is
/// one tap as strong as the beat asks ("amp" 1 to 255: a light tick far off, the strongest tap on
/// top of it). Everything else asked there is Android's and is not here.
enum Haptics {
  static let tap = UIImpactFeedbackGenerator(style: .heavy)

  static func register(_ messenger: FlutterBinaryMessenger) {
    let channel = FlutterMethodChannel(name: "ouispy/perm", binaryMessenger: messenger)
    channel.setMethodCallHandler { call, result in
      guard call.method == "vibrate" else { return result(FlutterMethodNotImplemented) }
      let args = call.arguments as? [String: Any] ?? [:]
      let amp = min(max(args["amp"] as? Int ?? 255, 1), 255)
      tap.impactOccurred(intensity: CGFloat(amp) / 255)
      tap.prepare() // the next beat's tap comes without a wait
      result(true)
    }
  }
}

/// TALK's speaker and microphone on an iPhone (lib/data/talk_audio.dart), channel ouispy/talk and
/// the event channel ouispy/talk/mic, as the Mac's (macos/Runner/MainFlutterWindow.swift):
/// - playStart {rate}, play {pcm}, playStop: an AVAudioEngine player node, its mixer resampling
///   mono 16-bit to the speaker; play answers the ms still queued
/// - micPermission {ask}: the microphone's permission (asked once when [ask])
/// - micStart {rate}, micStop: an input tap converted to mono 16-bit at the rate, its chunks sent
///   on ouispy/talk/mic
/// One audio session for both: play and record, out of the loudspeaker (not the earpiece) unless
/// headphones are in, mixed with whatever else plays (music is not stopped by it), and let go
/// when both are off. A call or a route change (headphones in or out) stops the engines: they go
/// on once it is over.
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
  private var micRate: Double = 8000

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
    // a call (or another app taking the audio) stops the engines; they go on once it is over
    NotificationCenter.default.addObserver(forName: AVAudioSession.interruptionNotification, object: nil, queue: .main) { [weak self] n in
      guard let self, let raw = n.userInfo?[AVAudioSessionInterruptionTypeKey] as? UInt,
        AVAudioSession.InterruptionType(rawValue: raw) == .ended
      else { return }
      self.resume()
    }
  }

  func onListen(withArguments arguments: Any?, eventSink events: @escaping FlutterEventSink) -> FlutterError? {
    sink = events
    return nil
  }

  func onCancel(withArguments arguments: Any?) -> FlutterError? {
    sink = nil
    return nil
  }

  // ------------------------------------------------------------ the session

  /// The session on for the speaker or the microphone: play and record, so the microphone can come
  /// on while the speaker plays without the category changing under it.
  private func sessionOn() -> Bool {
    let s = AVAudioSession.sharedInstance()
    let opts: AVAudioSession.CategoryOptions = [.defaultToSpeaker, .allowBluetoothA2DP, .mixWithOthers]
    do {
      if s.category != .playAndRecord || s.categoryOptions != opts {
        try s.setCategory(.playAndRecord, mode: .default, options: opts)
      }
      try s.setActive(true)
      return true
    } catch {
      return false
    }
  }

  /// The session let go once neither the speaker nor the microphone is on.
  private func sessionOff() {
    guard out == nil, input == nil else { return }
    try? AVAudioSession.sharedInstance().setActive(false, options: .notifyOthersOnDeactivation)
  }

  /// After a call: the session back, and whichever engine was on started again.
  private func resume() {
    guard out != nil || input != nil, sessionOn() else { return }
    if let e = out, let p = player {
      setPending(0)
      if !e.isRunning { try? e.start() }
      p.play()
    }
    if let e = input, !e.isRunning { try? e.start() }
  }

  // ------------------------------------------------------------ the speaker

  private func playStart(rate: Int) -> Bool {
    if out != nil && Double(rate) == playRate { return true }
    if out != nil { playStop() } // (another rate: made again)
    guard rate > 0, let f = AVAudioFormat(standardFormatWithSampleRate: Double(rate), channels: 1) else { return false }
    guard sessionOn() else { return false }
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
      sessionOff()
      return false
    }
    p.play()
    out = e
    player = p
    setPending(0)
    // another output (headphones in or out, a Bluetooth speaker): the engine stops; it goes on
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
    sessionOff()
  }

  // ------------------------------------------------------------ the microphone

  private func permission(ask: Bool, _ done: @escaping (Bool) -> Void) {
    if #available(iOS 17.0, *) {
      switch AVAudioApplication.shared.recordPermission {
      case .granted: done(true)
      case .undetermined where ask:
        AVAudioApplication.requestRecordPermission { ok in DispatchQueue.main.async { done(ok) } }
      default: done(false)
      }
    } else {
      let s = AVAudioSession.sharedInstance()
      switch s.recordPermission {
      case .granted: done(true)
      case .undetermined where ask:
        s.requestRecordPermission { ok in DispatchQueue.main.async { done(ok) } }
      default: done(false)
      }
    }
  }

  private func micStart(rate: Int) -> Bool {
    if input != nil && Double(rate) == micRate { return true }
    if input != nil { micStop() } // (another rate: made again)
    guard rate > 0, sessionOn() else { return false }
    micRate = Double(rate)
    let e = AVAudioEngine()
    let node = e.inputNode
    let inFmt = node.outputFormat(forBus: 0)
    guard inFmt.sampleRate > 0, inFmt.channelCount > 0,
      let outFmt = AVAudioFormat(commonFormat: .pcmFormatInt16, sampleRate: micRate, channels: 1, interleaved: true),
      let conv = AVAudioConverter(from: inFmt, to: outFmt)
    else {
      sessionOff()
      return false
    }
    conv.downmix = true // every channel the input has, into one
    node.installTap(onBus: 0, bufferSize: 1024, format: inFmt) { [weak self] buf, _ in
      self?.convert(buf, conv, outFmt)
    }
    do {
      e.prepare()
      try e.start()
    } catch {
      node.removeTap(onBus: 0)
      sessionOff()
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
    sessionOff()
  }
}
