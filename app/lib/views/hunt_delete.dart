// A long press on a device's row in the foxhunt area (Devices > Hunt's Detections, Wardrive and
// Probes, and the Probes live page; a right-click on a computer): a sheet, as a chat's is, that
// says which device and which list, then
//   Delete <its name or MAC>    off every one of the hunt's lists till it is heard again
//   Delete all in <the list>    that list emptied, with how many it takes; the others keep theirs
//   Cancel
// The tap in the sheet is the one step: no dialog after it. Nothing is destroyed: Detect, the
// Feed, the wardrives, the device's page and the exports keep everything, and a device heard again
// is listed again (data/hunt_deletes.dart). The device hunted is never taken off while it is
// hunted: deleting it stops its hunt first (the sheet says so), and Delete all leaves it. The
// main lists have none of it: their long press is theirs (det_menu.dart).
import 'package:flutter/material.dart';

import '../data/blue_modes.dart' show Board;
import '../data/hunt_deletes.dart';
import '../main.dart';
import '../theme.dart';
import 'fox_app_hunt.dart' show FoxAppHunt;
import 'hunt_stop.dart' show huntMark, reconHunts, stopHunt;

/// The devices hunted now, by MAC: the board's target, the app's own hunt's. They stay on the
/// hunt's lists whatever was deleted.
Set<String> huntedNow() {
  final b = Board.I, t = b.ctl.foxTarget;
  return {
    if (t.isNotEmpty && b.unified && b.modeId == 'foxhunter') t.toUpperCase(),
    if (FoxAppHunt.I.running) FoxAppHunt.I.mac.toUpperCase(),
  };
}

/// [mac], heard last at [heard] (s, the phone's clock), shows in [list]: never deleted from it,
/// heard since, or hunted now ([keep]: [huntedNow]).
bool huntShows(String mac, HuntList list, double heard, Set<String> keep) {
  final del = HuntDeletes.I;
  if (del.none(list)) return true;
  return keep.contains(mac.toUpperCase()) || del.shows(mac, list, heard);
}

/// What the sheet did.
enum HuntDel { one, all }

/// The sheet for [mac] (what its row calls it: [name], '' its MAC) in [list]; [count] is how many
/// devices Delete all takes off it ([keepsHunted]: the one hunted is in it and stays). Delete all
/// is greyed while a search narrows the list ([searching]): it takes the whole list. Returns the
/// pick, null for Cancel.
Future<HuntDel?> huntDeleteSheet(
  BuildContext context, {
  required String mac,
  String name = '',
  required HuntList list,
  required int count,
  bool hunted = false,
  bool keepsHunted = false,
  bool searching = false,
}) => showSheet<HuntDel>(
  context: context,
  backgroundColor: C.panel,
  // large text on a narrow phone: the sheet grows, and scrolls past the screen, rather than cut
  isScrollControlled: true,
  builder: (d) {
    final named = name.isNotEmpty && name.toUpperCase() != mac.toUpperCase();
    final who = named ? name : mac;
    Widget act(HuntDel? a, String key, IconData icon, String title, String what, {bool on = true, Color color = C.red}) => ListTile(
      key: ValueKey(key),
      enabled: on,
      leading: Icon(icon, color: on ? color : C.faint),
      title: Text(title, style: T.row.copyWith(color: on ? color : C.faint)),
      subtitle: what.isEmpty ? null : Text(what, style: T.meta.copyWith(height: 1.4)),
      onTap: () => Navigator.pop(d, a),
    );
    final takes = switch (list) {
      HuntList.detections => 'Every device detected so far, Live and History, till each is detected again.',
      HuntList.wardrive => 'Every device in it till each is heard again.',
      HuntList.probes => 'Every device heard probing so far till each probes again.',
      HuntList.probesLive => 'Every device heard probing so far, off this page till each probes again.',
    };
    final others = list == HuntList.probesLive ? 'The hunt\'s Probes keeps its own.' : 'The other lists keep theirs.';
    final all = searching
        ? 'Clear the search first: Delete all takes the whole list.'
        : count == 0
        ? 'Nothing else in it: the device hunted stays while you hunt it.'
        : [takes, if (keepsHunted) 'The device hunted stays while you hunt it.', others].join(' ');
    return SafeArea(
      child: SingleChildScrollView(
        child: Column(
          key: const ValueKey('huntDel-sheet'),
          mainAxisSize: MainAxisSize.min,
          crossAxisAlignment: CrossAxisAlignment.stretch,
          children: [
            Padding(
              padding: const EdgeInsets.fromLTRB(16, 14, 16, 12),
              child: Row(
                crossAxisAlignment: CrossAxisAlignment.start,
                children: [
                  Padding(padding: const EdgeInsets.only(top: 2), child: huntMark(22, hunted ? C.green : C.accent)),
                  const SizedBox(width: 12),
                  Expanded(
                    child: Column(
                      crossAxisAlignment: CrossAxisAlignment.start,
                      children: [
                        // its name wraps, never cut; its MAC whole on one line (it shrinks to fit
                        // rather than break between its bytes)
                        if (named) ...[Text(name, style: T.row.copyWith(fontSize: 16, fontWeight: FontWeight.w600)), const SizedBox(height: 2)],
                        FittedBox(
                          fit: BoxFit.scaleDown,
                          alignment: Alignment.centerLeft,
                          child: Text(mac, maxLines: 1, softWrap: false, style: named ? T.code.copyWith(fontSize: 12.5) : T.code.copyWith(fontSize: 15, color: C.text)),
                        ),
                        const SizedBox(height: 2),
                        Text(hunted ? 'In ${list.label}, hunted now' : 'In ${list.label}', style: T.meta.copyWith(color: hunted ? C.green : null)),
                      ],
                    ),
                  ),
                ],
              ),
            ),
            const Divider(height: 1, color: C.silkLine),
            act(
              HuntDel.one,
              'huntDel-one',
              Ph.trash,
              hunted ? 'Stop the hunt and delete $who' : 'Delete $who',
              '${hunted ? 'Its hunt stops, then it is' : 'It is'} off the hunt\'s lists till it is heard again. Detect, the Feed, the wardrives and its page keep it.',
            ),
            act(HuntDel.all, 'huntDel-all', Ph.trash, 'Delete all in ${list.label} ($count)', all, on: !searching && count > 0),
            act(null, 'huntDel-cancel', Ph.x, 'Cancel', '', color: C.text),
            const SizedBox(height: 6),
          ],
        ),
      ),
    );
  },
);

/// [mac]'s row held in [list]: its sheet ([huntDeleteSheet]), then what was picked done. Delete
/// stops the hunt on it first when it is the device hunted (the board's, or the app's own), then
/// takes it off the hunt's lists; Delete all empties [list]. A toast says what went (the hunt's
/// own says it stopped, with Hunt again). Returns the pick, null for Cancel.
Future<HuntDel?> huntDelete(
  BuildContext context, {
  required String mac,
  String name = '',
  required HuntList list,
  required int count,
  bool keepsHunted = false,
  bool searching = false,
}) async {
  final u = mac.toUpperCase();
  final hunted = huntedNow().contains(u);
  final pick = await huntDeleteSheet(context, mac: u, name: name, list: list, count: count, hunted: hunted, keepsHunted: keepsHunted, searching: searching);
  if (pick == null) return null;
  final m = App.I.m, del = HuntDeletes.I;
  if (pick == HuntDel.one) {
    if (reconHunts(u)) await stopHunt(name: name);
    if (FoxAppHunt.I.running && FoxAppHunt.I.mac.toUpperCase() == u) FoxAppHunt.I.stop();
    del.delete(u);
    if (!hunted) m.toast('${name.isNotEmpty && name.toUpperCase() != u ? name : u} is off the hunt\'s lists till it is heard again');
  } else {
    del.deleteAll(list);
    m.toast('${list.label} emptied: each device comes back when it is heard again');
  }
  return pick;
}
