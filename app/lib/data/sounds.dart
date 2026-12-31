// How the phone sounds off. Flutter has no audio player and the app carries no audio
// package, so the Tab5's jingles (tones.dart, made as WAVs in res/raw at five volumes) play
// as Android notification-channel sounds: one channel per event, volume and vibrate setting,
// the stale ones deleted when those change. An event that should only sound (a node down,
// a test) posts a notification that clears itself after 3 s. The find-it beep is the system
// click (SystemSound), which Android plays only with touch sounds on. An iPhone plays the same
// tones as its notifications' sounds, each written once into the app's Library/Sounds (iOS takes
// a notification's sound from there by name), a sound alone cleared after 3 s as on Android. A
// desktop (the Mac app, the Linux app) plays the same tones itself (desk_audio.dart) and posts its
// notifications silent, the find-it beep too.
import 'dart:async';
import 'dart:io' show File, Platform;

import 'package:flutter/foundation.dart';
import 'package:flutter/scheduler.dart' show AppLifecycleState, SchedulerBinding;
import 'package:flutter/services.dart';
import 'package:flutter_local_notifications/flutter_local_notifications.dart';
import 'package:path_provider/path_provider.dart' show getLibraryDirectory;

import 'car_screen.dart' show CarScreen;
import 'desk.dart' show deskBuild;
import 'desk_audio.dart';
import 'model.dart';
import 'settings.dart';
import 'tones.dart';

export 'tones.dart' show Sfx;

class Sounds {
  Sounds._();
  static final I = Sounds._();

  FlutterLocalNotificationsPlugin? _n;
  bool ready = false;
  late Settings s;
  late Model m;
  int _id = 2000;

  static String label(Sfx e) => switch (e) {
    Sfx.hit => 'Other signature hit',
    Sfx.flock => 'Flock / ALPR camera',
    Sfx.police => 'Police / body cam',
    Sfx.glasses => 'Smart glasses / wearable',
    Sfx.tracker => 'Item tracker',
    Sfx.follow => 'Following you',
    Sfx.mesh => 'Meshtastic node',
    Sfx.watch => 'Flagged device',
    Sfx.drone => 'Drone (Remote ID)',
    Sfx.nodeDown => 'Node down',
    Sfx.nodeUp => 'Node back',
    Sfx.lost => 'Lost node seen',
  };

  /// The event's own switch (ALL SOUNDS and Silence all are checked by [allowed]). A lost
  /// node being seen always sounds while sounds are on: it is the fleet's alarm.
  bool eventOn(Sfx e) => switch (e) {
    Sfx.hit => s.sndHit,
    Sfx.flock => s.sndFlock,
    Sfx.police => s.sndPolice,
    Sfx.glasses => s.sndGlasses,
    Sfx.tracker => s.sndTracker,
    Sfx.follow => s.sndFollow,
    Sfx.mesh => s.sndMesh,
    Sfx.watch => s.sndWatch,
    Sfx.drone => s.sndDrone,
    Sfx.nodeDown => s.sndNodeDown,
    Sfx.nodeUp => s.sndNodeUp,
    Sfx.lost => true,
  };

  bool allowed(Sfx e) => s.alertSound && !m.muteAll && eventOn(e);

  void bind(FlutterLocalNotificationsPlugin n, bool ok, Settings settings, Model model) {
    _n = n;
    ready = ok;
    s = settings;
    m = model;
    tidy();
    // the volume, vibrate or Sound on silent changing makes new channels: drop the old ones
    var was = (vol, s.vibrate, s.alarmSound);
    s.addListener(() {
      if ((vol, s.vibrate, s.alarmSound) == was) return;
      was = (vol, s.vibrate, s.alarmSound);
      tidy();
    });
  }

  AndroidFlutterLocalNotificationsPlugin? get _android => _n?.resolvePlatformSpecificImplementation<AndroidFlutterLocalNotificationsPlugin>();

  int get vol => snapVolume(s.volume);

  /// [e]'s channel at [vol], buzzing or not, at the alarm's volume ([alarm]) or the notifications'.
  /// A channel's sound is fixed once Android has it, so each mix has its own; so is whether it puts a
  /// card on the screen ([card]).
  static String channelOf(Sfx e, int vol, bool vib, {bool alarm = false, bool card = true}) => '${toneName(e, vol)}_${vib ? 'v' : 'q'}${alarm ? '_a' : ''}${card ? '' : '_c'}';
  String _quiet({bool card = true}) => '${s.vibrate ? 'alerts_quiet_v' : 'alerts_quiet_q'}${card ? '' : '_c'}';

  /// Whether an alert comes as a card over the screen. In front on a car's screen the app's own page
  /// says it (car_view.dart), the tone as ever: a card there lies over the map and the Recon's lamps.
  /// Behind the car's own map or music it comes, as on a phone.
  static bool get _card => !(CarScreen.I.on && SchedulerBinding.instance.lifecycleState == AppLifecycleState.resumed);

  /// Whether [e] plays at the alarm's volume (Sound on silent, the user 2026-12-07: a phone on
  /// vibrate in the car made no sound): Android plays an alarm's sound whatever the ringer says
  /// (silent, vibrate), and Do Not Disturb lets alarms through unless it is set to block them.
  /// An alert's tone only, never a node's jingle.
  bool alarmFor(Sfx e) => s.alarmSound && e != Sfx.nodeDown && e != Sfx.nodeUp;

  /// Drop the channels of other volumes / vibrate settings, so the system's list holds one per event.
  Future<void> tidy() async {
    final a = _android;
    if (a == null || !ready) return;
    try {
      final keep = {
        for (final card in [true, if (CarScreen.I.on) false]) ...[
          for (final e in Sfx.values) channelOf(e, vol, s.vibrate, alarm: alarmFor(e), card: card),
          _quiet(card: card),
        ],
      };
      for (final c in await a.getNotificationChannels() ?? const <AndroidNotificationChannel>[]) {
        if ((c.id.startsWith('sfx_') || c.id.startsWith('alerts_quiet_')) && !keep.contains(c.id)) {
          await a.deleteNotificationChannel(channelId: c.id);
        }
      }
    } catch (_) {}
  }

  static Int64List _buzz(Sfx e) => Int64List.fromList(switch (e) {
    Sfx.hit => [0, 150, 80, 150],
    Sfx.flock => [0, 90, 55, 90, 80, 200],
    Sfx.police => [0, 140, 70, 140, 70, 220],
    Sfx.glasses => [0, 60, 50, 60, 50, 120],
    Sfx.tracker => [0, 60, 60, 60, 60, 60, 120, 300],
    Sfx.follow => [0, 110, 60, 110, 60, 110, 60, 350],
    Sfx.mesh => [0, 200, 100, 200],
    Sfx.watch => [0, 120, 90, 120, 90, 260],
    Sfx.drone => [0, 300, 120, 300, 120, 300],
    Sfx.nodeDown => [0, 90, 90, 90],
    Sfx.nodeUp => [0, 60],
    Sfx.lost => [0, 500, 200, 500, 200, 500],
  });

  static void _haptic(Sfx? e) {
    switch (e) {
      case Sfx.nodeUp || Sfx.nodeDown:
        HapticFeedback.mediumImpact();
      case null || Sfx.hit:
        HapticFeedback.heavyImpact();
      default:
        HapticFeedback.heavyImpact();
        Future.delayed(const Duration(milliseconds: 180), HapticFeedback.heavyImpact);
        Future.delayed(const Duration(milliseconds: 360), HapticFeedback.heavyImpact);
    }
  }

  /// Say something: a notification when [notify], the event's tone when [sound] is set.
  /// Neither: a buzz in the hand when vibrate is on. Callers check the switches. Answers the id
  /// of the notification left in the shade, or null when none was (a sound alone clears itself).
  /// [badge]: the number an iPhone puts on the app's icon with it (an alert's: alerts.dart).
  Future<int?> out({Sfx? sound, Sfx? kind, required String title, required String body, required bool notify, int? badge}) async {
    if (deskBuild) return _deskOut(sound: sound, title: title, body: body, notify: notify);
    final e = sound ?? kind;
    if (!ready || _n == null || (sound == null && !notify) || !await _enabled()) {
      if (s.vibrate) _haptic(e);
      return null;
    }
    final vib = s.vibrate;
    final card = _card;
    final loud = card && e != Sfx.nodeDown && e != Sfx.nodeUp; // node news: no heads-up banner
    final alarm = sound != null && alarmFor(sound);
    final android = sound != null
        ? AndroidNotificationDetails(
            channelOf(sound, vol, vib, alarm: alarm, card: card),
            card ? label(sound) : '${label(sound)}, in the car',
            channelDescription: alarm
                ? 'The ${label(sound).toLowerCase()} sound at volume $vol, at the alarm\'s volume: heard on silent and vibrate too'
                : 'The ${label(sound).toLowerCase()} sound at volume $vol',
            importance: loud ? Importance.high : Importance.defaultImportance,
            priority: loud ? Priority.high : Priority.defaultPriority,
            playSound: true,
            sound: RawResourceAndroidNotificationSound(toneName(sound, vol)),
            audioAttributesUsage: alarm ? AudioAttributesUsage.alarm : AudioAttributesUsage.notification,
            enableVibration: vib,
            vibrationPattern: vib ? _buzz(sound) : null,
            timeoutAfter: notify ? null : 3000,
            color: const Color(0xFF3DFF9A), // the app icon's green (C.green): its moon in the shade
          )
        : AndroidNotificationDetails(
            _quiet(card: card),
            card ? 'Alerts without sound' : 'Alerts without sound, in the car',
            channelDescription: 'Alerts while their sound is off',
            importance: card ? Importance.high : Importance.defaultImportance,
            priority: card ? Priority.high : Priority.defaultPriority,
            playSound: false,
            enableVibration: vib,
            color: const Color(0xFF3DFF9A), // the app icon's green (C.green): its moon in the shade
          );
    final iphone = defaultTargetPlatform == TargetPlatform.iOS;
    final tone = iphone && sound != null ? await iosTone(sound) : null;
    final id = _id++ % 1000 + 2000;
    try {
      await _n!.show(
        id: id,
        title: title,
        body: body,
        notificationDetails: NotificationDetails(
          android: android,
          iOS: DarwinNotificationDetails(presentAlert: notify, presentBanner: notify, presentList: notify, presentSound: sound != null, sound: tone, badgeNumber: notify ? badge : null),
        ),
      );
      // a sound alone clears itself, as Android's does (timeoutAfter): an iPhone lists it while
      // the app is not in front
      if (iphone && !notify) unawaited(Future.delayed(const Duration(seconds: 3), () => _n?.cancel(id: id)).catchError((_) {}));
      return notify ? id : null;
    } catch (_) {
      if (s.vibrate) _haptic(e);
      return null;
    }
  }

  /// An iPhone's sound for [e] at the volume set: the same tone as a phone's and a desktop's, a WAV
  /// written once into the app's Library/Sounds, where iOS looks for a notification's sound by its
  /// file's name. Null (iOS's own sound) when it could not be written.
  @visibleForTesting
  Future<String?> iosTone(Sfx e) async {
    try {
      final name = '${toneName(e, vol)}.wav';
      final f = File('${(await getLibraryDirectory()).path}/Sounds/$name');
      if (!await f.exists()) {
        await f.parent.create(recursive: true);
        final tmp = File('${f.path}.tmp');
        await tmp.writeAsBytes(toneWav(tunes[e]!, vol), flush: true);
        await tmp.rename(f.path);
      }
      return name;
    } catch (_) {
      return null;
    }
  }

  /// A desktop: the tone played here (as loud as the phone's at the same volume), the
  /// notification posted silent, and only when [notify] (a sound alone posts nothing). No buzz:
  /// a computer has nothing to vibrate. Answers the notification's id, as [out].
  Future<int?> _deskOut({Sfx? sound, required String title, required String body, required bool notify}) async {
    if (sound != null) unawaited(DeskAudio.I.play(sound, vol));
    if (!notify || !ready || _n == null) return null;
    final id = _id++ % 1000 + 2000;
    try {
      await _n!.show(
        id: id,
        title: title,
        body: body,
        notificationDetails: const NotificationDetails(
          macOS: DarwinNotificationDetails(presentAlert: true, presentBanner: true, presentList: true, presentSound: false),
          linux: LinuxNotificationDetails(suppressSound: true, category: LinuxNotificationCategory.device),
        ),
      );
      return id;
    } catch (_) {
      return null;
    }
  }

  bool? _enabledCache;
  DateTime _enabledAt = DateTime(0);
  Future<bool> _enabled() async {
    if (!Platform.isAndroid) return true;
    if (_enabledCache != null && timeNow().difference(_enabledAt).inSeconds < 30) return _enabledCache!;
    try {
      _enabledCache = await _android?.areNotificationsEnabled() ?? true;
    } catch (_) {
      _enabledCache = true;
    }
    _enabledAt = timeNow();
    return _enabledCache!;
  }

  /// Whether Android lets the app post (and so sound) at all; null off Android.
  Future<bool?> notificationsAllowed() async {
    if (!Platform.isAndroid) return null;
    _enabledCache = null;
    return _enabled();
  }

  /// The Sound page's TEST: the tone at the current volume, whatever the event's switch.
  Future<void> test(Sfx e) => out(sound: e, title: 'Sound test', body: label(e), notify: false);

  DateTime _lastTick = DateTime(0);

  /// The find-it beep, for the proximity page's pulse: the system click (a desktop, whose
  /// system click is silent: a short pip of its own, at the volume set).
  void proxTick() {
    if (!s.alertSound || !s.proxBeep || m.muteAll) return;
    final t = timeNow();
    if (t.difference(_lastTick).inMilliseconds < 120) return;
    _lastTick = t;
    if (deskBuild) {
      unawaited(DeskAudio.I.beep(vol));
      return;
    }
    SystemSound.play(SystemSoundType.click);
  }
}
