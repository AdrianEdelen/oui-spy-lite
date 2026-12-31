// A long press on a detection's row, in any list (the Feed, Detect, Alerts, the Drones tab,
// the FPV tab; a right click on a desktop): a sheet that says which one, and Delete. The sheet
// is the one step: Delete deletes, with no dialog after it, and a toast says what went.
//   a detected device         every detection of it (export.dart deleteDetection)
//   a Remote ID drone          its detections, its flights and its log, its other radios too
//   an FPV find                that find; a row that stands for its channel (the Feed's,
//                              the FPV tab's transmitters) every find on the channel
//   a wardrive's detection     (Detect's list: a wardriven device a watch rule flags) off the
//                              detections and the maps until it is heard again (wd_flag.dart
//                              wdForget); the device stays in the wardrives that heard it
//   a wardrive's device        (a plain one in the Feed) not a detection: it goes with the
//                              wardrives that heard it (Wardrive tab), and the sheet says so,
//                              its Delete greyed out
//   an FPV picture             (a lock snap or a snapshot, in the FPV tab's strip or large)
//                              the picture; the find it was taken for stays
// Names, notes, groups, kits and saved pictures stay; what is heard again is listed again.
import 'package:flutter/material.dart';

import '../data/dashboard.dart';
import '../data/desk.dart' show thisMachine;
import '../data/export.dart' show deleteDetection;
import '../data/fpv.dart';
import '../data/wardrive.dart';
import '../main.dart';
import '../theme.dart';
import 'common.dart' show deviceTitle;
import 'wd_flag.dart' show wdFlag, wdForget;

/// Where a delete takes things from, as the sheet words it.
String _fromHere() => App.I.link is Dashboard ? 'on the dashboard' : 'from $thisMachine';

/// The sheet: [title] and [sub] say which detection; [label] is its Delete; [what] says what
/// Delete takes; [delete] does it and returns the toast. [off]: why it cannot be deleted here
/// (Delete greyed out, with the reason under it). [deleted] runs after a delete (a list drops
/// the row at once).
Future<void> detMenu(
  BuildContext context, {
  required String title,
  String sub = '',
  String label = 'Delete this detection',
  required String what,
  required Future<String> Function() delete,
  String? off,
  VoidCallback? deleted,
}) async {
  final pick = await showSheet<bool>(
    context: context,
    builder: (c) => SafeArea(
      child: ListView(
        shrinkWrap: true,
        padding: const EdgeInsets.only(bottom: 8),
        children: [
          Padding(
            padding: const EdgeInsets.fromLTRB(20, 18, 20, 0),
            child: Text(title, style: T.title.copyWith(fontSize: 20)), // wraps, never cut short
          ),
          if (sub.isNotEmpty)
            Padding(
              padding: const EdgeInsets.fromLTRB(20, 4, 20, 0),
              child: Text(sub, style: T.code.copyWith(fontSize: 13)),
            ),
          const SizedBox(height: 8),
          ListTile(
            key: const ValueKey('det-delete'),
            enabled: off == null,
            leading: Icon(Ph.trash, color: off == null ? C.red : C.faint),
            title: Text(
              label,
              style: TextStyle(fontFamily: sans, color: off == null ? C.red : C.faint, fontWeight: FontWeight.w600),
            ),
            subtitle: Text(off ?? what, style: T.meta.copyWith(fontSize: 13)),
            onTap: () => Navigator.pop(c, true),
          ),
        ],
      ),
    ),
  );
  if (pick != true) return;
  App.I.m.toast(await delete());
  deleted?.call();
}

/// A detected device's sheet (a row of the Feed, Detect or Alerts; a drone's card): Delete takes
/// every detection of [mac], and a Remote ID drone ([drone]) with its flights and its log.
/// [wardrive]: a wardrive's device, not a detection (its Delete greyed out, the sheet says why).
Future<void> deviceDetMenu(BuildContext context, String mac, {String title = '', bool drone = false, bool wardrive = false, VoidCallback? deleted}) {
  final k = mac.toUpperCase();
  return detMenu(
    context,
    title: title.isNotEmpty ? title : deviceTitle(k),
    sub: k,
    what: drone
        ? 'The drone goes ${_fromHere()} for good: its detections, its flights and its log. Its name and notes stay; heard again, it is listed again.'
        : 'Every detection of it goes ${_fromHere()} for good. Its name, notes and group stay; caught again, it is listed again.',
    off: wardrive ? 'A wardrive’s device, not a detection: it goes when the wardrives that heard it are deleted (Wardrive tab).' : null,
    delete: () async {
      final n = await deleteDetection(App.I.link, App.I.m, k, drone: drone);
      if (n == null) return "didn't delete: the dashboard did not answer";
      return drone ? 'drone deleted' : 'detection deleted';
    },
    deleted: deleted,
  );
}

/// A wardrive's detection (a device a watch rule or a node's catch flags, in Detect's list):
/// Delete takes it off the detections and the maps' red marks until it is heard again
/// ([wdForget]); the device stays in the wardrives that heard it.
Future<void> wardriveDetMenu(BuildContext context, String mac, {String title = '', VoidCallback? deleted}) {
  final k = mac.toUpperCase();
  WdDevice? dev;
  for (final x in Wardrive.I.withFlagged) {
    if (x.mac.toUpperCase() == k && wdFlag(x) != null) {
      dev = x;
      break;
    }
  }
  final d = dev;
  return detMenu(
    context,
    title: title.isNotEmpty ? title : deviceTitle(k),
    sub: k,
    what: 'It is no detection until it is heard again: off this list and the maps’ red marks. The device stays in the wardrives that heard it.',
    off: d == null ? 'No detection any more.' : null,
    delete: () async {
      if (d != null) wdForget(d);
      return 'detection deleted';
    },
    deleted: deleted,
  );
}

/// An FPV find's sheet: Delete takes [d], or with [channel] (a row that stands for its channel:
/// the Feed's, the FPV tab's transmitters) every find on its channel ([Fpv.forget]).
Future<void> fpvDetMenu(BuildContext context, FpvDet d, {bool channel = false, VoidCallback? deleted}) => detMenu(
  context,
  title: 'FPV  ${d.name}',
  sub: '${d.mhz} MHz',
  what: channel
      ? 'Every find on ${d.name} goes from $thisMachine for good, their map pins with them. Saved pictures stay.'
      : 'This find goes from $thisMachine for good, its map pin with it. Saved pictures stay.',
  delete: () async {
    Fpv.I.forget(d, channel: channel);
    return channel ? 'FPV ${d.name} deleted' : 'FPV find deleted';
  },
  deleted: deleted,
);

/// A saved FPV picture's sheet (a lock snap or a snapshot, in the FPV tab's strip or large):
/// Delete takes the picture off the phone ([Fpv.forgetSnap]); the find it was taken for stays.
/// [when] says when it was taken, as the strip words it.
Future<void> snapMenu(BuildContext context, FpvSnap s, {String when = '', VoidCallback? deleted}) => detMenu(
  context,
  title: '${s.lock ? 'Lock snap' : 'Snapshot'}  ${s.name}',
  sub: when,
  label: 'Delete this picture',
  what: s.lock ? 'The picture goes from $thisMachine for good. The find it was taken for stays.' : 'The picture goes from $thisMachine for good.',
  delete: () async {
    await Fpv.I.forgetSnap(s);
    return 'picture deleted';
  },
  deleted: deleted,
);
