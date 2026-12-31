// Near you now (the user, 2026-12-07, "so the app needs love then?": once a device's alert was
// out, the phone went quiet while the device was still there and the Recon kept beeping). Each
// device the user was told stays around or follows us is kept in view while it is still near:
// - Android: a notification of its own that stays up, silent, its clock counting from the first
//   sighting of this visit (or this trip), with what it is, its signal and the node hearing it,
//   brought up to date as the reports come (the Recon reports a device it still hears every 10 s;
//   the notification changes at most every [nearPostS], and is put up again every [nearKeepS]
//   while nothing changes, so one left behind by an app that stopped goes by itself);
// - gone: unheard for [nearGoneS], it comes down and a note says so ("GONE AFTER 6 MIN"),
//   silent, left in the shade; heard again on the same visit or trip, it is near again, its clock
//   as it was (the follow log says whether it is the same: FollowLog.toldNow);
// - a reminder (Settings > Following, off until set): the watched device's knock again every 1,
//   2 or 5 minutes while any is near, naming what is.
// An iPhone and a computer keep no notification up (theirs cannot stay up with a clock): the gone
// note alone there, and the reminder. Swiped away, a device's notification stays away until it
// is gone and back. Silence everything, or Notifications off, takes them all down.
import 'dart:async';

import 'follow.dart' show followSpan;
import 'model.dart';

/// Unheard this long (s), a device near us is gone: the Recon reports one it still hears every
/// 10 s, so this is several reports missed, room enough for a mesh node's to come round.
const nearGoneS = 90.0;

/// A device's notification changes at most this often (s)...
const nearPostS = 10.0;

/// ...and is put up again this often while nothing changes (s), each time to go by itself after
/// [nearTimeoutMs] unless put up again: one left by an app that stopped does not stay for good.
const nearKeepS = 60.0;
const nearTimeoutMs = 180000;

/// The notifications' ids: a device's while it is near from [nearIdBase], its gone note 1000 on.
/// (The alerts' are 2000-2999, the link's 8, ATAK's 7.)
const nearIdBase = 4000, nearGoneBase = 5000;

/// One device near us, or gone from us.
class NearDev {
  NearDev(this.mac, this.slot, {required this.following, required this.since, required this.heard});
  final String mac;

  /// Its place among the ids ([nearIdBase] + slot near, [nearGoneBase] + slot gone).
  final int slot;
  int get id => nearIdBase + slot;
  int get goneId => nearGoneBase + slot;

  /// Told as following us (else staying around).
  bool following;

  /// When its visit or trip began (wall s): its clock counts from it.
  double since;

  /// When a report of it last came (wall s).
  double heard;

  /// When it went (wall s), 0 while it is near.
  double goneAt = 0;
  bool get gone => goneAt > 0;

  /// The node that heard it last, and how loud, as the newest report said.
  String node = '';
  int? rssi;

  /// Its notification: up now; the system has listed it; swiped away (stays away until it is gone
  /// and back); what it said, and when it went up (wall s).
  bool up = false, listed = false, dismissed = false;
  String text = '';
  double postedAt = 0;
}

/// A notification as [NearYou] puts it up.
class NearNote {
  const NearNote(this.id, this.title, this.body, {this.since, this.ongoing = false, this.following = false});
  final int id;
  final String title, body;

  /// While it is near: when its clock started (the notification counts up from it).
  final DateTime? since;

  /// Stays up while it is near (the gone note does not).
  final bool ongoing;
  final bool following;
}

class NearYou {
  NearYou(
    this.m, {
    required this.post,
    required this.cancel,
    required this.showing,
    required this.remind,
    required this.told,
    required this.on,
    required this.live,
    this.keepsUp = true,
    double Function()? clock,
  }) : clock = clock ?? (() => clockNow());

  /// The app's (alerts.dart puts it up with the notifications).
  static NearYou? I;

  final Model m;

  /// Puts [n] up, or brings the one with its id up to date.
  final Future<void> Function(NearNote n) post;
  final Future<void> Function(int id) cancel;

  /// The ids the system lists now: one swiped away is not among them.
  final Future<Set<int>> Function() showing;

  /// The reminder: the watched device's knock, with these words.
  final void Function(String title, String body) remind;

  /// Whether [mac] was told on the visit or trip it is on now, and since when (model time):
  /// FollowLog.toldNow.
  final ({bool following, double since})? Function(String mac) told;

  /// Whether notifications may go up: Notifications on, Silence everything off.
  final bool Function() on;

  /// Whether a link is up (a board, the dashboard): with none, what is near cannot be heard.
  final bool Function() live;

  /// This platform keeps a notification up with a clock (Android).
  final bool keepsUp;

  /// Wall time (s); tests set it.
  final double Function() clock;

  /// How often the reminder sounds (minutes), 0 never: Settings > Following.
  int Function() remindMin = () => 0;

  /// The devices told, near or gone, by address.
  final near = <String, NearDev>{};

  final _slots = <String, int>{};
  int _nextSlot = 0;
  double _nextRemind = 0;
  int _remindWas = 0;
  Timer? _timer;

  /// The devices near now, the one near longest first.
  List<NearDev> get nearNow => [for (final d in near.values) if (!d.gone) d]..sort((a, b) => a.since.compareTo(b.since));

  int _slot(String k) => _slots[k] ??= _nextSlot++ % 1000;

  /// The app's: a tick every 5 s, and a notification left up by a run before taken down.
  Future<void> start() async {
    _timer ??= Timer.periodic(const Duration(seconds: 5), (_) => unawaited(tick()));
    if (!keepsUp) return;
    try {
      for (final id in await showing()) {
        if (id >= nearIdBase && id < nearIdBase + 1000) await cancel(id);
      }
    } catch (_) {}
  }

  void stop() {
    _timer?.cancel();
    _timer = null;
  }

  /// [mac] was just told as staying around or following us: near from the first sighting of that
  /// visit or trip.
  void toldNow(String mac) {
    final k = mac.toUpperCase();
    if (k.isEmpty) return;
    final q = told(k);
    final now = clock();
    final since = q == null ? now : _wall(q.since).clamp(0, now).toDouble();
    final d = near[k];
    if (d != null && !d.gone) {
      d.following = d.following || (q?.following ?? false);
      d.heard = now;
      _put(d, force: true);
      return;
    }
    if (d != null) {
      _back(d, following: q?.following ?? false, since: since);
    } else {
      _new(k, following: q?.following ?? false, since: since);
    }
    _put(near[k]!, force: true);
  }

  /// [k] near from [since]: a gone note of an earlier visit of its comes down.
  NearDev _new(String k, {required bool following, required double since}) {
    final d = near[k] = NearDev(k, _slot(k), following: following, since: since, heard: clock());
    unawaited(cancel(d.goneId));
    return d;
  }

  /// [mac] heard live, at [ts] (model time; one from a catch-up, heard a while ago, is not now) by
  /// [node], at [rssi]: near again if it was told on the visit or trip it is on, and its
  /// notification brought up to date.
  void heard(String mac, {double? ts, String node = '', int? rssi}) {
    final k = mac.toUpperCase();
    if (k.isEmpty || (ts != null && m.now - ts > nearGoneS)) return;
    var d = near[k];
    if (d == null || d.gone) {
      // after the app started again, or back after it went: as the follow log says
      final q = told(k);
      if (q == null) {
        near.remove(k); // a new visit, not told yet: the follow log tells it when it is due
        return;
      }
      final since = _wall(q.since).clamp(0, clock()).toDouble();
      if (d == null) {
        d = _new(k, following: q.following, since: since);
      } else {
        _back(d, following: q.following, since: since);
      }
    }
    // the first report with its node or signal: at once (told a moment before, it had neither)
    final first = (d.node.isEmpty && node.isNotEmpty) || (d.rssi == null && rssi != null);
    d.heard = clock();
    if (node.isNotEmpty) d.node = node.toUpperCase();
    if (rssi != null) d.rssi = rssi;
    _put(d, force: first);
  }

  /// Forgets [mac] (its detections deleted, or it is the user's own): its notifications go.
  void forget(String mac) {
    final d = near.remove(mac.toUpperCase());
    if (d != null) _down(d);
  }

  /// Forgets every one (all detections deleted).
  void clear() {
    for (final d in near.values) {
      _down(d);
    }
    near.clear();
  }

  /// Every few seconds (the app's timer; tests call it): what went, the notifications swiped away
  /// or not allowed now, the reminder.
  Future<void> tick() async {
    final now = clock();
    final allowed = on();
    for (final d in [...near.values]) {
      if (d.gone) {
        // its visit or trip long over: a new one is told again when due
        if (now - d.goneAt > 3600) near.remove(d.mac);
        continue;
      }
      if (now - d.heard > nearGoneS) {
        _went(d, now);
      } else if (!allowed && d.up) {
        d.up = false;
        unawaited(cancel(d.id));
      } else if (allowed && !d.up && !d.dismissed) {
        _put(d, force: true);
      }
    }
    if (keepsUp && allowed && near.values.any((d) => d.up)) await _swiped();
    _reminder(now);
  }

  /// The model's time [ts] as wall time (s).
  double _wall(double ts) => ts - m.clockOffset;

  void _back(NearDev d, {required bool following, required double since}) {
    d
      ..goneAt = 0
      ..following = following
      ..since = since
      ..dismissed = false
      ..listed = false
      ..up = false
      ..text = '';
    unawaited(cancel(d.goneId));
  }

  /// What it is, as its alert said (Model.followAlert): its name, else what the device list or
  /// its newest detection calls it.
  String _who(NearDev d) {
    final t = m.targets[d.mac];
    final descr = (t?.descr.isNotEmpty ?? false) ? t!.descr : (m.dets.where((x) => x.mac == d.mac).firstOrNull?.descr ?? '');
    return m.labelOf(d.mac, descr);
  }

  String _nearBody(NearDev d) {
    final t = m.targets[d.mac];
    Seen? s;
    if (t != null && t.seen.isNotEmpty) s = t.seen.reduce((a, b) => a.age <= b.age ? a : b);
    final rssi = d.rssi ?? s?.rssi;
    final node = d.node.isNotEmpty ? d.node : (s?.node ?? '');
    return [_who(d), if (rssi != null) '$rssi dBm', if (node.isNotEmpty) 'heard by ${m.nodeName(node)}'].join('  ·  ');
  }

  /// Its notification up, or brought up to date: at once when [force], else when what it says
  /// changed and [nearPostS] has gone by, or [nearKeepS] has.
  void _put(NearDev d, {bool force = false}) {
    if (!keepsUp || d.dismissed || !on()) return;
    final now = clock();
    final text = _nearBody(d);
    final due = force || !d.up || now - d.postedAt >= nearKeepS || (text != d.text && now - d.postedAt >= nearPostS);
    if (!due) return;
    d
      ..text = text
      ..postedAt = now
      ..up = true;
    unawaited(
      post(
        NearNote(
          d.id,
          d.following ? 'FOLLOWING YOU' : 'STAYING AROUND',
          text,
          since: DateTime.fromMillisecondsSinceEpoch((d.since * 1000).round()),
          ongoing: true,
          following: d.following,
        ),
      ),
    );
  }

  void _down(NearDev d) {
    d.up = false;
    unawaited(cancel(d.id));
    unawaited(cancel(d.goneId));
  }

  /// [d] unheard for [nearGoneS]: its notification down, and a note that it went (none for one
  /// swiped away: the user had seen enough of it).
  void _went(NearDev d, double now) {
    d.goneAt = now;
    final wasUp = d.up;
    d.up = false;
    if (wasUp || keepsUp) unawaited(cancel(d.id));
    if (d.dismissed || !on()) return;
    final at = DateTime.fromMillisecondsSinceEpoch((d.heard * 1000).round());
    final hm = '${at.hour.toString().padLeft(2, '0')}:${at.minute.toString().padLeft(2, '0')}';
    final node = d.node.isNotEmpty ? ' by ${m.nodeName(d.node)}' : '';
    unawaited(
      post(
        NearNote(
          d.goneId,
          'GONE AFTER ${followSpan(d.heard - d.since).toUpperCase()}',
          [
            _who(d),
            d.following ? 'was following you' : 'was staying around',
            'last heard $hm$node',
            if (!live()) 'no board linked now',
          ].join('  ·  '),
          following: d.following,
        ),
      ),
    );
  }

  /// The ones the system no longer lists, after it had listed them: swiped away.
  Future<void> _swiped() async {
    final Set<int> ids;
    try {
      ids = await showing();
    } catch (_) {
      return;
    }
    for (final d in near.values) {
      if (!d.up) continue;
      if (ids.contains(d.id)) {
        d.listed = true;
      } else if (d.listed) {
        d
          ..up = false
          ..dismissed = true;
      }
    }
  }

  /// The knock again while any is near, every [remindMin] minutes (counted from when one was
  /// first near, or the setting changed).
  void _reminder(double now) {
    final every = remindMin();
    final still = [for (final d in nearNow) if (!d.dismissed) d];
    if (every <= 0 || still.isEmpty) {
      _nextRemind = 0;
      return;
    }
    if (_nextRemind == 0 || every != _remindWas) {
      _remindWas = every;
      _nextRemind = now + every * 60;
      return;
    }
    if (now < _nextRemind) return;
    _nextRemind = now + every * 60;
    final one = still.length == 1;
    remind(
      'STILL NEAR',
      one ? '${_who(still.first)}  ·  ${followSpan(now - still.first.since)}' : '${still.length} still near: ${[for (final d in still) _who(d)].join(', ')}',
    );
  }
}
