// Deleting from the foxhunt area's lists: Devices > Hunt's Detections, Wardrive and Probes, and
// the Probes live page (the user: "add long press to give the option to delete any foxhunt
// device, or the option to delete them all"). A long press on a row (a right-click on a
// computer) offers that device, or every one in that list (views/hunt_delete.dart).
//
// Nothing is destroyed. A device deleted is off every one of those lists as of then; a list's
// Delete all empties that list alone, as of then. A list shows a device again once it is heard
// after that: a new detection of it, a wardrive sighting, a probe request. The wardrives, the
// detections in Detect and the Feed, the device's page and every export keep all of it. What is
// kept is only when: each device deleted, and each list's Delete all, on the phone (shared
// preferences), so they hold across a restart. The times are the phone's clock (s).
import 'dart:convert';
import 'dart:math' as math;

import 'package:flutter/foundation.dart';
import 'package:shared_preferences/shared_preferences.dart';
import 'steady.dart';

/// The foxhunt area's lists, each with its own Delete all.
enum HuntList {
  detections('Detections'),
  wardrive('Wardrive'),
  probes('Probes'),
  probesLive('Probes live');

  const HuntList(this.label);

  /// How the sheet names it.
  final String label;
}

class HuntDeletes extends ChangeNotifier {
  HuntDeletes({double Function()? clock}) : _clock = clock;

  /// The app's own (a test gives one of its own).
  static HuntDeletes I = HuntDeletes();

  final double Function()? _clock;

  /// The phone's clock (s): the one the deletes are kept in.
  double get now => _clock?.call() ?? clockNow();

  static const _key = 'hunt.deletes.v1';

  /// At most this many devices' deletes are kept; past it the oldest go (a device deleted that
  /// long ago, and in a list unheard since, would show there again). Smaller in a test.
  @visibleForTesting
  static int cap = 5000;

  final _dev = <String, double>{}; // MAC (AA:BB:CC:DD:EE:FF) -> when it was deleted
  final _list = <HuntList, double>{}; // a list -> when it was emptied (Delete all)

  /// Goes up with every delete: what a list works out from its rows is worked out again then.
  int rev = 0;

  /// Nothing deleted that touches [list] (no device deleted, the list never emptied): every
  /// row of it shows, with nothing to look up.
  bool none(HuntList list) => _dev.isEmpty && !_list.containsKey(list);

  /// When [mac] last went from [list] (its own delete or the list's Delete all, the later); 0,
  /// never.
  double cut(String mac, HuntList list) {
    final l = _list[list] ?? 0;
    if (_dev.isEmpty) return l;
    return math.max(l, _dev[mac.toUpperCase()] ?? 0);
  }

  /// [mac], heard last at [heard] (s, the phone's clock), shows in [list]: never deleted from it,
  /// or heard since.
  bool shows(String mac, HuntList list, double heard) {
    final c = cut(mac, list);
    return c <= 0 || heard > c;
  }

  /// How many devices' deletes are kept.
  int get devices => _dev.length;

  /// [mac] off every one of the hunt's lists, as of now.
  void delete(String mac) {
    _dev[mac.toUpperCase()] = now;
    if (_dev.length > cap) {
      // the oldest go first
      final old = _dev.entries.toList()..sort((a, b) => a.value.compareTo(b.value));
      for (final e in old.take(_dev.length - cap)) {
        _dev.remove(e.key);
      }
    }
    _changed();
  }

  /// Every device in [list] off it, as of now; the other lists keep theirs.
  void deleteAll(HuntList list) {
    _list[list] = now;
    // a device's own delete from before every list was emptied says nothing more
    if (_list.length == HuntList.values.length) {
      final all = _list.values.reduce(math.min);
      _dev.removeWhere((_, t) => t <= all);
    }
    _changed();
  }

  Future<void>? _saving;

  /// The last save, done (tests wait for it).
  Future<void> get saved => _saving ?? Future<void>.value();

  void _changed() {
    rev++;
    notifyListeners();
    _saving = _save();
  }

  Future<void> _save() async {
    try {
      final p = await SharedPreferences.getInstance();
      await p.setString(_key, jsonEncode({'dev': _dev, 'list': {for (final e in _list.entries) e.key.name: e.value}}));
    } catch (_) {}
  }

  /// What was kept on the phone (at the app's start).
  Future<void> load() async {
    try {
      final p = await SharedPreferences.getInstance();
      final s = p.getString(_key);
      if (s == null) return;
      final j = jsonDecode(s);
      if (j is! Map) return;
      final dev = j['dev'], list = j['list'];
      if (dev is Map) {
        for (final e in dev.entries) {
          if (e.value is num) _dev[e.key.toString().toUpperCase()] = (e.value as num).toDouble();
        }
      }
      if (list is Map) {
        for (final l in HuntList.values) {
          final v = list[l.name];
          if (v is num) _list[l] = v.toDouble();
        }
      }
      rev++;
      notifyListeners();
    } catch (_) {}
  }
}
