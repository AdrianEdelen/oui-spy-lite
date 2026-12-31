// Phone-side alerting: each alert (a new or watched device), a drone turning up, a node
// dropping off or coming back and a lost node being seen becomes a notification, a sound
// and a buzz, each switchable (Settings, Sound); the in-app banner and toasts come from the
// model. Silence all stops every one of them.
import 'dart:async';
import 'dart:io' show File, Platform;
import 'dart:ui' show Color;

import 'package:flutter/foundation.dart' show TargetPlatform, defaultTargetPlatform, visibleForTesting;
import 'package:flutter/services.dart' show MethodChannel, MissingPluginException;
import 'package:flutter/widgets.dart' show AppLifecycleListener, AppLifecycleState, WidgetsBinding;
import 'package:flutter_local_notifications/flutter_local_notifications.dart';

import 'blue_modes.dart' show Board;
import 'desk.dart' show deskBuild;
import 'det_kinds.dart';
import 'follow.dart' show FollowLog;
import 'mesh_sensors.dart' show senseDesc, senseFacts;
import 'model.dart';
import 'near_you.dart';
import 'one_question.dart';
import 'settings.dart';
import 'sounds.dart';
import 'talk_chat.dart';

const detectGapS = 2.0; // the dashboard's ALERT_GAP_MS: a burst of alerts is one sound
const droneGapS = 2.0;
const nodeSoundGapS = 30.0; // the Tab5: a flapping link sounds once per 30 s at most

/// The tone an alert plays. A board reports a detection only when one of its filters matched
/// (Axon's OUI or company ID, Meta's service, a Flock camera...), so every one is a filter hit
/// and sounds: a watched device its knock, a tracker and a Meshtastic node their own tones
/// (det_kinds.dart), anything else the filter hit's own tone, each on its own switch (Settings,
/// Sound). 0.2.218 gave every hit the watched device's knock; before it, only a phone watch
/// rule's match beeped and the rest had a soft chirp, so an Axon camera the Recon knew by its
/// company ID (no Axon OUI on its address) went by with a chirp while Meta glasses beeped.
Sfx alertSfx(Alert a) => a.follow != null || a.stay != null
    ? Sfx.follow
    : a.watch != null
    ? Sfx.watch
    : switch (a.kind?.kind) {
        DetKind.flock => Sfx.flock,
        DetKind.police => Sfx.police,
        DetKind.glasses => Sfx.glasses,
        DetKind.tracker => Sfx.tracker,
        DetKind.drone => Sfx.drone,
        DetKind.meshtastic => Sfx.mesh,
        DetKind.person || DetKind.sensor || null => Sfx.hit,
      };

/// An alert in a few words, as the banner over the screens says it: what was caught.
String alertHead(Alert a) => a.follow != null
    ? 'Following you'
    : a.stay != null
    ? 'Staying around'
    : a.watch != null
    ? 'Flagged device'
    : switch (a.kind?.kind) {
        DetKind.flock => a.kind!.what,
        DetKind.police => a.kind!.what,
        DetKind.glasses => a.kind!.what,
        DetKind.tracker => 'Tracker: ${a.kind!.what}',
        DetKind.drone => a.kind!.what,
        DetKind.meshtastic => 'Meshtastic node',
        DetKind.person => 'Presence detected',
        DetKind.sensor => a.kind!.what,
        null => 'Signature hit',
      };

/// The banner's head for the alerts not yet seen: one in its own words ([alertHead]); several,
/// what they are (people a mesh sensor saw are no signature hits).
String alertsHead(List<Alert> alerts, int unacked) {
  if (unacked <= 1 && alerts.isNotEmpty) return alertHead(alerts.first);
  final un = alerts.take(unacked);
  bool around(Alert a) => a.follow != null || a.stay != null;
  bool person(Alert a) => !around(a) && a.watch == null && a.kind?.kind == DetKind.person;
  if (un.isNotEmpty && un.every((a) => a.follow != null)) return '$unacked following you';
  if (un.isNotEmpty && un.every((a) => a.stay != null)) return '$unacked staying around';
  if (un.any(around)) return '$unacked alerts';
  if (un.isNotEmpty && un.every(person)) return 'Presence detected, $unacked times';
  if (un.any(person)) return '$unacked alerts';
  return '$unacked signature hits';
}

/// What the banner says under an alert's head, and its notification's body: what it is, the node
/// that heard it, how loud. Someone a mesh sensor saw was heard by no radio: the sensor, how far
/// they were, their pulse and breathing, how many; never the room's light (the user: "shouldnt show
/// lx in notifications"; it stays on the radar's page and in its readings).
String alertLine(Alert a, Model m, {String sep = '  ·  '}) {
  final d = a.det;
  if (a.follow ?? a.stay case final w?) return '${m.labelOf(d.mac, d.descr)}$sep$w';
  if (isSensed(d.type)) {
    final r = senseDesc(d.descr);
    return [m.nodeName(d.node), if (r.dist != null) '${r.dist!.toStringAsFixed(1)} m', ...senseFacts(d.descr, dist: false)].join(sep);
  }
  return '${m.labelOf(d.mac, d.descr)}$sep${m.nodeName(d.node)}$sep${d.rssi ?? '-'} dBm';
}

/// The number on the app's own icon (the user: "on the icon, red number"): the alerts not yet
/// seen, the number the moon wears. The Mac's Dock (MainFlutterWindow.swift) and an iPhone's home
/// screen (AppDelegate.swift) draw it red, set over the channel ouispy/badge. An Android launcher
/// draws its own from the app's notifications: each alert not yet seen has one, kept in step by
/// [AlertShade] (the link's and ATAK's ongoing ones are set to show none). Linux has none: its
/// release installs no .desktop entry a dock could put a count on.
class AppBadge {
  static const _ch = MethodChannel('ouispy/badge');

  /// The app's icon takes a number here.
  static bool get here => defaultTargetPlatform == TargetPlatform.macOS || defaultTargetPlatform == TargetPlatform.iOS;

  /// [n] on the icon; 0 takes it off.
  static Future<void> set(int n) async {
    if (!here) return;
    try {
      await _ch.invokeMethod<void>('set', {'n': n});
    } catch (_) {} // a runner without it
  }
}

/// An alert's notification in the shade.
class _InShade {
  _InShade(this.alert, this.at);
  final Alert alert;
  final DateTime at;
  bool seen = false; // the system has listed it showing
}

/// The alerts' notifications in the phone's shade (a Mac's or an iPhone's notification centre),
/// kept in step with the count of alerts not yet seen that the moon and the app's icon wear (the
/// user: "will clear as we clear notifications"):
/// - one swiped away, tapped open or cleared there (the shade's Clear all) takes one off the
///   count. Which are still showing the system says: about a second after each is posted, every
///   3 s while any are, and when the app comes back to the front;
/// - one the system never listed (notifications blocked, or past Android's cap per app) is let go
///   after 15 s, not counted;
/// - clearing the alerts in the app ([Model.ackAlerts]) takes all of theirs from the shade, and an
///   alert cleared on the board ([Model.ingestCleared]) its own.
/// Chat, drone, node and geofence notifications are not alerts and are never touched. Linux
/// cannot say what is showing, so there only clearing in the app counts.
class AlertShade {
  AlertShade(this.m, {required this.showing, required this.cancel, DateTime Function()? clock}) : _clock = clock ?? timeNow;
  final Model m;

  /// The ids of the app's notifications showing now; throws where the system cannot say.
  final Future<Iterable<int>> Function() showing;
  final Future<void> Function(int id) cancel;
  final DateTime Function() _clock;

  static const firstLook = Duration(seconds: 1);
  static const every = Duration(seconds: 3);
  static const neverShown = Duration(seconds: 15);
  static const keepMax = 200; // as many as the alerts list holds

  final _in = <int, _InShade>{};
  int _acks = 0; // the times the alerts were cleared in the app
  Timer? _tick;
  bool _busy = false;
  bool _blind = false; // the system cannot say (Linux): no looking

  /// The ids of the alerts' notifications in the shade, oldest first.
  @visibleForTesting
  List<int> get tracked => [..._in.keys];

  /// A mark to hand [posted]: the alerts cleared in the app since it was taken.
  int get mark => _acks;

  /// [a]'s notification went into the shade as [id]. One posted while the alerts were being
  /// cleared in the app (the clear after [since], a [mark] taken before posting) goes at once.
  void posted(int id, Alert a, {int? since}) {
    if (since != null && since != _acks) {
      unawaited(_drop(id));
      return;
    }
    _in.remove(id); // (an id used again goes to the end)
    _in[id] = _InShade(a, _clock());
    while (_in.length > keepMax) {
      _in.remove(_in.keys.first);
    }
    if (_blind) return;
    Timer(firstLook, () => unawaited(sweep()));
    _tick ??= Timer.periodic(every, (_) => unawaited(sweep()));
  }

  /// The shade as it is now against the alerts: what was cleared there comes off the count.
  Future<void> sweep() async {
    if (_busy) return;
    _busy = true;
    try {
      await _sweep();
    } finally {
      _busy = false;
      if (_in.isEmpty || _blind) _stop();
    }
  }

  Future<void> _sweep() async {
    // cleared on the board: gone from the alerts, so from the shade (the count went down with them)
    final kept = Set<Alert>.identity()..addAll(m.alerts);
    for (final id in [
      for (final e in _in.entries)
        if (!kept.contains(e.value.alert)) e.key,
    ]) {
      _in.remove(id);
      await _drop(id);
    }
    if (_in.isEmpty || _blind) return;
    final Set<int> now;
    try {
      now = {...await showing()};
    } on UnimplementedError {
      _blind = true; // Linux
      return;
    } on MissingPluginException {
      _blind = true;
      return;
    } catch (_) {
      return; // this time only
    }
    final t = _clock();
    var gone = 0;
    for (final id in [..._in.keys]) {
      final n = _in[id];
      if (n == null) continue; // cleared in the app meanwhile
      if (now.contains(id)) {
        n.seen = true;
      } else if (n.seen) {
        _in.remove(id);
        gone++;
      } else if (t.difference(n.at) >= neverShown) {
        _in.remove(id);
      }
    }
    if (gone > 0) m.alertsDismissed(gone);
  }

  /// The alerts cleared in the app: their notifications leave the shade.
  Future<void> acked() async {
    _acks++;
    final ids = [..._in.keys];
    _in.clear();
    _stop();
    for (final id in ids) {
      await _drop(id);
    }
  }

  Future<void> _drop(int id) async {
    try {
      await cancel(id);
    } catch (_) {}
  }

  void _stop() {
    _tick?.cancel();
    _tick = null;
  }
}

class AlertOut {
  AlertOut(this.m, this.s) {
    I = this;
  }
  static AlertOut? I;
  final Model m;
  final Settings s;
  final _n = FlutterLocalNotificationsPlugin();
  bool _ready = false;
  final Map<Sfx, double> _lastSound = {};

  /// The alerts' notifications in the shade, against the count of alerts not yet seen.
  late final shade = AlertShade(
    m,
    showing: () async => [
      for (final a in await _n.getActiveNotifications())
        if (a.id != null) a.id!,
    ],
    cancel: (id) => _n.cancel(id: id),
  );
  AppLifecycleListener? _life;
  int _onIcon = -1;

  /// Android 13 and up asks the person whether the app may post: once a run, when there is a screen to ask on (in a car
  /// the app may have started without one). Its alerts do not wait for the answer.
  bool _asked = false;
  Future<void> _mayPost() async {
    final android = _n.resolvePlatformSpecificImplementation<AndroidFlutterLocalNotificationsPlugin>();
    final life = WidgetsBinding.instance.lifecycleState;
    if (_asked || android == null || !(life == null || life == AppLifecycleState.resumed || life == AppLifecycleState.inactive)) return;
    _asked = true;
    try {
      await oneQuestion(android.requestNotificationsPermission);
    } catch (_) {}
  }

  Future<void> start() async {
    try {
      _ready =
          await _n.initialize(
            settings: InitializationSettings(
              // Android: the app icon's moon, white on clear (tool/make_notify_icon.py). A small icon
              // is drawn from its alpha alone: the launcher icon, an opaque square, came out a plain
              // white square. The link and ATAK notifications (Kotlin) wear the same moon.
              android: const AndroidInitializationSettings('@drawable/ic_stat_moon'),
              iOS: const DarwinInitializationSettings(requestAlertPermission: true, requestSoundPermission: true, requestBadgePermission: true),
              macOS: const DarwinInitializationSettings(requestAlertPermission: true, requestSoundPermission: true, requestBadgePermission: true),
              // Linux: without its settings initialize threw, and no notification was ever posted;
              // the app's icon on them (the bundle's data/app_icon.png)
              linux: LinuxInitializationSettings(defaultActionName: 'Open', defaultSuppressSound: true, defaultIcon: _linuxIcon()),
            ),
          ) ??
          false;
    } catch (_) {
      _ready = false;
    }
    unawaited(_mayPost());
    Sounds.I.bind(_n, _ready, s, m);
    m.alertStream.listen(_fire);
    m.meshEvents.listen(_event);
    TalkChat.I.onNew = _chat;
    // cleared in the app: off the phone too
    m.acked.listen((_) => unawaited(shade.acked()));
    // back in front: what was cleared from the shade meanwhile comes off the count at once
    _life ??= AppLifecycleListener(
      onResume: () {
        unawaited(shade.sweep());
        unawaited(_mayPost());
      },
    );
    // the count on the app's icon, as on the moon (none left over from the last run)
    m.addListener(_icon);
    _icon();
    // a device staying around or following us, kept in view while it is near (near_you.dart)
    NearYou.I = NearYou(
      m,
      post: _nearPost,
      cancel: (id) async {
        try {
          await _n.cancel(id: id);
        } catch (_) {}
      },
      showing: () async => {
        for (final a in await _n.getActiveNotifications())
          if (a.id != null) a.id!,
      },
      remind: _remind,
      told: (mac) => FollowLog.I.toldNow(mac),
      on: () => _ready && s.notify && !m.muteAll,
      live: () => m.conns.values.any((c) => c.live),
      keepsUp: !deskBuild && defaultTargetPlatform == TargetPlatform.android,
    )..remindMin = (() => s.nearRemindMin);
    unawaited(NearYou.I!.start());
  }

  /// A device near us in the shade (near_you.dart): silent, no count on the icon, its clock
  /// running while it is near (Android); its gone note silent and in the list alone elsewhere.
  Future<void> _nearPost(NearNote n) async {
    if (!_ready) return;
    try {
      await _n.show(
        id: n.id,
        title: n.title,
        body: n.body,
        notificationDetails: NotificationDetails(
          android: AndroidNotificationDetails(
            'near_you',
            'Near you',
            channelDescription: 'A device staying around or following you, while it is still near, and when it goes. No sound.',
            importance: Importance.defaultImportance,
            priority: Priority.defaultPriority,
            playSound: false,
            enableVibration: false,
            silent: true,
            onlyAlertOnce: true,
            ongoing: n.ongoing,
            autoCancel: !n.ongoing,
            showWhen: true,
            when: n.since?.millisecondsSinceEpoch,
            usesChronometer: n.since != null,
            timeoutAfter: n.ongoing ? nearTimeoutMs : null,
            channelShowBadge: false,
            category: AndroidNotificationCategory.status,
            styleInformation: BigTextStyleInformation(n.body),
            color: n.following ? const Color(0xFFFF4D5E) : const Color(0xFFFFB547), // C.red, C.amber
          ),
          iOS: const DarwinNotificationDetails(presentAlert: true, presentBanner: false, presentList: true, presentSound: false),
          macOS: const DarwinNotificationDetails(presentAlert: true, presentBanner: false, presentList: true, presentSound: false),
          linux: const LinuxNotificationDetails(suppressSound: true),
        ),
      );
    } catch (_) {}
  }

  /// The reminder while a device is still near: the watched device's knock (on its switch), no
  /// notification left behind.
  void _remind(String title, String body) {
    if (m.muteAll) return;
    unawaited(Sounds.I.out(sound: _sound(Sfx.follow, detectGapS, shares: const [Sfx.hit, Sfx.flock, Sfx.police, Sfx.glasses, Sfx.tracker, Sfx.follow, Sfx.mesh, Sfx.watch, Sfx.drone]), kind: Sfx.follow, title: title, body: body, notify: false));
  }

  void _icon() {
    if (m.alertsUnacked == _onIcon) return;
    _onIcon = m.alertsUnacked;
    unawaited(AppBadge.set(_onIcon));
  }

  /// A chat message heard while the app is not in front (a phone in a pocket, the Mac behind other
  /// windows): a notification, without a sound of its own (the board chirps), buzzing as Settings
  /// says. In front, the Talk tab's badge says it.
  Future<void> _chat(ChatMsg c) async {
    if (m.muteAll || !s.notify) return;
    if (WidgetsBinding.instance.lifecycleState == AppLifecycleState.resumed) return;
    final who = m.nodeName(c.from);
    final body = c.voice > 0 ? voiceText(c) : (c.pic != null ? 'A picture' : (c.lost ? 'A picture that did not come through' : c.text));
    final conv = TalkChat.I.convs[c.conv];
    final title = conv != null && conv.group ? 'CHAT  $who in ${conv.name.isEmpty ? 'a group' : conv.name}' : (c.dm ? 'CHAT  $who to you' : 'CHAT  $who');
    await Sounds.I.out(title: title, body: body, notify: true);
  }

  static double get _wall => clockNow();

  /// Linux: the app's icon beside its executable, for its notifications.
  static LinuxNotificationIcon? _linuxIcon() {
    if (!Platform.isLinux) return null;
    final exe = Platform.resolvedExecutable;
    final f = File('${exe.substring(0, exe.lastIndexOf('/'))}/data/app_icon.png');
    return f.existsSync() ? FilePathLinuxIcon(f.path) : null;
  }

  /// The event's tone if its switches allow it and it has not just sounded.
  Sfx? _sound(Sfx e, double gapS, {Iterable<Sfx>? shares}) {
    if (!Sounds.I.allowed(e)) return null;
    final t = _wall;
    for (final k in [e, ...?shares]) {
      if (t - (_lastSound[k] ?? -1e9) < gapS) return null;
    }
    _lastSound[e] = t;
    return e;
  }

  /// Its notification's title.
  static String titleOf(Alert a) {
    final d = a.det;
    if (a.follow != null) return 'FOLLOWING YOU';
    if (a.stay != null) return 'STAYING AROUND';
    if (a.watch != null) return 'FLAGGED  ${a.watch}';
    return switch (a.kind?.kind) {
      DetKind.flock => a.kind!.what.toUpperCase(),
      DetKind.police => a.kind!.what.toUpperCase(),
      DetKind.glasses => a.kind!.what.toUpperCase(),
      DetKind.drone => a.kind!.what.toUpperCase(),
      DetKind.tracker => 'TRACKER  ${a.kind!.what}',
      DetKind.meshtastic => 'MESHTASTIC NODE',
      DetKind.person => 'PRESENCE DETECTED',
      DetKind.sensor => 'SENSOR  ${a.kind!.what}',
      null => 'SIGNATURE HIT  ${d.type.isEmpty ? d.dom.toUpperCase() : d.type}',
    };
  }

  Future<void> _fire(Alert a) async {
    if (m.muteAll) return;
    final d = a.det;
    final who = m.labelOf(d.mac, d.descr);
    final e = alertSfx(a);
    if (e == Sfx.follow && Board.I.attached && Board.I.hasLiteFw) {
      unawaited(Board.I.alertBoardFollow());
    }
    final mark = shade.mark;
    final id = await Sounds.I.out(
      sound: _sound(e, detectGapS, shares: const [Sfx.hit, Sfx.flock, Sfx.police, Sfx.glasses, Sfx.tracker, Sfx.follow, Sfx.mesh, Sfx.watch, Sfx.drone]),
      kind: e,
      title: titleOf(a),
      body: a.follow != null || a.stay != null
          ? '$who  ${a.follow ?? a.stay}'
          : isSensed(d.type)
          ? alertLine(a, m, sep: '  ')
          : '$who  ${d.rssi ?? ''} dBm  heard by ${m.nodeName(d.node)}',
      notify: s.notify && _ready,
      badge: m.alertsUnacked,
    );
    if (id != null) shade.posted(id, a, since: mark);
  }

  Future<void> _event(MeshEvent e) async {
    if (m.muteAll) return;
    switch (e.kind) {
      case MeshEventKind.drone:
        await Sounds.I.out(sound: _sound(Sfx.drone, droneGapS), kind: Sfx.drone, title: e.title, body: e.body, notify: s.notify);
      case MeshEventKind.nodeDown || MeshEventKind.nodeUp:
        // a toast in the app (the model's); here only the jingle
        final x = e.kind == MeshEventKind.nodeDown ? Sfx.nodeDown : Sfx.nodeUp;
        final snd = _sound(x, nodeSoundGapS, shares: const [Sfx.nodeDown, Sfx.nodeUp]);
        if (snd != null) await Sounds.I.out(sound: snd, title: e.title, body: e.body, notify: false);
      case MeshEventKind.lostNode:
        await Sounds.I.out(sound: _sound(Sfx.lost, droneGapS), kind: Sfx.lost, title: e.title, body: e.body, notify: s.notify);
      case MeshEventKind.geofence:
        await Sounds.I.out(sound: _sound(Sfx.watch, detectGapS), kind: Sfx.watch, title: e.title, body: e.body, notify: s.notify);
    }
  }
}
