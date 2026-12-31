// A capture file on a board's card, or a capture's copy in its memory, as the PCAP page's
// Files on the card and a mode's Capture files list it (capture_view.dart, recon_ctl_view.dart).
// Its row: the name (the one given it here, else the card's, the card's then under it), its
// size, and two buttons: Download saves it to this phone's Downloads (Download/OUI-SPY Recon/
// Captures), Share hands it on (to Wireshark, or anywhere); a tap on the row shares, as it
// always did. A hold (a right click on a desktop) opens a sheet with Rename and Delete:
//   Rename   the name the app lists it by and saves and shares it as. The card keeps its own
//            (cap-NNNN: the firmware has no rename, and the PCAP page lists the card's cap-
//            files). Kept on this phone by the card's name and size: a finished capture never
//            changes size, and a new capture that takes a deleted one's number (the firmware
//            takes the first free one) is not the file that was named.
//   Delete   off the card (capdel), its name with it. The sheet is the one step, as a
//            detection's is (det_menu.dart): Delete deletes, and a toast says so.
//   Delete all  every capture on the board in one command (`capdel *`): its card's files (the
//            PCAP and BLE SNIFF modes' too), the copies in its memory (all an OUI SPY keeps), the
//            names given them here, and this machine's own copies of them (what Share wrote:
//            capDir; on a phone also what an older app left in its documents and the share
//            sheet's last copy). What was saved to Downloads stays, and so does the capture being
//            written. The same one step as Delete: no dialog, a toast says what went.
// A copy in memory has no name of its own and goes at the next capture or with Delete all: its
// Rename and Delete are greyed out, saying so (grey out, never hide). The file being written
// waits for the stop.
import 'dart:io';
import 'dart:typed_data';

import 'package:flutter/material.dart';
import 'package:intl/intl.dart';
import 'package:path_provider/path_provider.dart';

import '../data/blue_modes.dart';
import '../data/capture.dart';
import '../data/desk.dart' show thisMachine;
import '../data/public_files.dart';
import '../data/share_out.dart';
import '../data/steady.dart';
import '../main.dart';
import '../theme.dart';
import 'common.dart' show askText;

/// The file coming off a board now (the console carries one at a time), or null.
final capBusy = ValueNotifier<String?>(null);

/// Bumped when a name is given or taken back, or a file deleted: the rows show it at once.
final capNamesVer = ValueNotifier<int>(0);

// what the actions reach (a test sets its own)
Future<Uint8List> Function(Board b, CapFile f) capBytes = (b, f) => b.capDownload(f.name);
/// Where this machine's own copies go: what Share hands on (the share sheet reads it after the
/// tap) and what Download writes before it is saved to Downloads. The app's own folder, never the
/// user's (a desktop's documents folder is the user's Documents), so Delete all can empty it.
Future<Directory> Function() capDir = () async => Directory('${(await getTemporaryDirectory()).path}/captures');

/// Where an older app (to 0.2.264) left its copies, and the share sheet its last one: on Android
/// the app's own documents and the share cache, emptied of captures by Delete all. A desktop's
/// documents folder is the user's Documents, and an iPhone's is what the Files app shows (the
/// captures saved there, public_files.dart): never touched.
Future<List<Directory>> Function() capOldDirs = () async => [
  if (Platform.isAndroid) await getApplicationDocumentsDirectory(),
  if (Platform.isAndroid) Directory('${(await getTemporaryDirectory()).path}/share_plus'),
];
Future<String?> Function(String path, String name) capSave = (path, name) => PublicFiles.save(path, name: name, sub: 'Captures');
Future<void> Function(String path, String name) capShare = (path, name) => shareFile(path, subject: name, sub: 'Captures');

/// The key a name is kept by: the card's name and the file's size.
String capKey(CapFile f) => '${f.name}|${f.size}';

/// The name given [f] on this phone, or '' (a copy in memory takes none).
String capGiven(CapFile f) => f.ring ? '' : (App.I.s.capNames[capKey(f)] ?? '');

String _ext(CapFile f) =>
    f.ring ? (f.name == 'ring:cap' ? '.pcapng' : '.pcap') : (f.name.toLowerCase().endsWith('.pcapng') ? '.pcapng' : '.pcap');

/// The name [f] is saved and shared as: the name given it, with the card file's extension;
/// else the card's own; a copy in memory, named for what it is and when it came off.
String capFileName(CapFile f, [DateTime? now]) {
  if (f.ring) {
    final stem = f.name == 'ring:cap' ? 'ouispy-capture' : 'ouispy-${f.mode}';
    return '$stem-${DateFormat('yyyyMMdd-HHmmss').format(now ?? timeNow())}${_ext(f)}';
  }
  final g = capGiven(f);
  if (g.isEmpty) return f.name;
  return g.toLowerCase().endsWith(_ext(f)) ? g : '$g${_ext(f)}';
}

/// A name as typed, made fit for a file: no path separators or characters a file system
/// refuses, no leading dots, at most 80 characters. '' takes the name back.
String capCleanName(String typed) {
  var n = typed.trim().replaceAll(RegExp(r'[/\\:*?"<>|\x00-\x1f]'), '-').replaceFirst(RegExp(r'^\.+'), '').trim();
  if (n.length > 80) n = n.substring(0, 80).trim();
  return n;
}

/// Gives [f] the name [typed] (cleaned), or takes its name back ('' or the card's own).
Future<void> capRename(CapFile f, String typed) async {
  final s = App.I.s;
  final n = capCleanName(typed);
  final stem = f.name.replaceFirst(RegExp(r'\.pcap(ng)?$', caseSensitive: false), '');
  if (n.isEmpty || n == f.name || n == stem) {
    s.capNames.remove(capKey(f));
  } else {
    s.capNames[capKey(f)] = n;
  }
  await s.save();
  capNamesVer.value++;
}

/// [f] off [b] (over the connection: USB is fast, Bluetooth about a minute a megabyte), then
/// saved to Downloads ([share] false) or handed on. One at a time; a toast says how it went.
Future<void> capTake(Board b, CapFile f, {required bool share}) async {
  if (capBusy.value != null) return;
  capBusy.value = f.name;
  final name = capFileName(f);
  try {
    final bytes = await capBytes(b, f);
    final dir = await capDir();
    await dir.create(recursive: true);
    final file = File('${dir.path}/$name');
    await file.writeAsBytes(bytes, flush: true);
    if (share) {
      await capShare(file.path, name);
    } else {
      final to = await capSave(file.path, name);
      try {
        await file.delete(); // the copy in Downloads is the one kept
      } catch (_) {}
      App.I.m.toast(to == null ? 'Could not save $name to ${PublicFiles.placeName}' : 'Saved $name to ${PublicFiles.placeOf('Captures')}');
    }
  } catch (e) {
    App.I.m.toast('Download failed: $e');
  } finally {
    capBusy.value = null;
  }
}

String _bytes(int n) => n < 1024 ? '$n B' : n < 1 << 20 ? '${(n / 1024).toStringAsFixed(1)} KB' : '${(n / (1 << 20)).toStringAsFixed(1)} MB';

/// What a list calls [f]: [ringTitle] for a copy in memory (the list's own words for it).
String capTitle(CapFile f, String ringTitle) {
  if (f.ring) return ringTitle;
  final g = capGiven(f);
  return g.isNotEmpty ? g : f.name;
}

/// The line under the name: the card's name when it was given another, the size, and
/// RECORDING while it is being written.
String capSub(CapFile f, {bool recording = false}) =>
    [if (capGiven(f).isNotEmpty) f.name, _bytes(f.size), if (recording) 'RECORDING'].join('  ·  ');

/// A file's row. [recording]: the file being written, whose buttons wait for the stop.
class CapFileRow extends StatelessWidget {
  const CapFileRow(this.b, this.f, {super.key, required this.ringTitle, this.recording = false, Color? color}) : _color = color;
  final Board b;
  final CapFile f;
  final String ringTitle;
  final bool recording;

  /// The file icon's colour (the list's own; the theme's accent unless given one).
  Color get color => _color ?? C.accent;
  final Color? _color;

  @override
  Widget build(BuildContext context) => ListenableBuilder(
    listenable: Listenable.merge([capBusy, capNamesVer]),
    builder: (context, _) {
      final busy = capBusy.value;
      final free = busy == null && !recording;
      void menu() => capMenu(context, b, f, ringTitle: ringTitle, recording: recording);
      return InkWell(
        onTap: free ? () => capTake(b, f, share: true) : null,
        onLongPress: menu,
        onSecondaryTap: menu,
        child: Padding(
          padding: const EdgeInsets.fromLTRB(14, 6, 4, 6),
          child: Row(
            children: [
              Icon(f.ring ? Ph.memory : Ph.fileArrowDown, size: 19, color: recording ? C.red : color),
              const SizedBox(width: 12),
              Expanded(
                child: Column(
                  crossAxisAlignment: CrossAxisAlignment.start,
                  children: [
                    Text(capTitle(f, ringTitle), style: T.row.copyWith(fontSize: 14)),
                    const SizedBox(height: 2),
                    Text(capSub(f, recording: recording), style: T.code.copyWith(fontSize: 11, color: recording ? C.red : C.muted)),
                  ],
                ),
              ),
              const SizedBox(width: 4),
              if (busy == f.name)
                const Padding(
                  padding: EdgeInsets.all(14),
                  child: SizedBox(width: 18, height: 18, child: CircularProgressIndicator(strokeWidth: 2)),
                )
              else ...[
                IconButton(
                  key: ValueKey('cap-download-${f.name}'),
                  tooltip: 'Download',
                  icon: Icon(Ph.downloadSimple, size: 20, color: free ? C.accent : C.faint),
                  onPressed: free ? () => capTake(b, f, share: false) : null,
                ),
                IconButton(
                  key: ValueKey('cap-share-${f.name}'),
                  tooltip: 'Share',
                  icon: Icon(Ph.shareNetwork, size: 20, color: free ? C.accent : C.faint),
                  onPressed: free ? () => capTake(b, f, share: true) : null,
                ),
              ],
            ],
          ),
        ),
      );
    },
  );
}

/// This machine's own copies of captures off its disk ([capDir]; on a phone also what an older app
/// left and the share sheet's last copy, [capOldDirs]); what was saved to Downloads stays. Returns
/// how many went.
Future<int> capForgetCopies() async {
  var n = 0;
  Future<void> sweep(Directory d, {required bool all}) async {
    try {
      if (!await d.exists()) return;
      await for (final e in d.list(followLinks: false)) {
        if (e is! File) continue;
        final name = e.uri.pathSegments.last.toLowerCase();
        if (!all && !name.endsWith('.pcap') && !name.endsWith('.pcapng')) continue;
        try {
          await e.delete();
          n++;
        } catch (_) {} // one that will not go: the rest still do
      }
    } catch (_) {} // a folder that cannot be read: nothing of ours in it
  }

  await sweep(await capDir(), all: true);
  for (final d in await capOldDirs()) {
    await sweep(d, all: false);
  }
  return n;
}

/// Delete all: every capture off [b] in one command (`capdel *`), then the names given its files
/// here and [capForgetCopies]; the Kept readout forgets them too. Every row's buttons wait while it
/// runs (hundreds of card files take a while). Returns the toast. A refusal deletes nothing here.
Future<String> capDeleteAll(Board b) async {
  if (capBusy.value != null) return capBusy.value == '*' ? 'Deleting every capture now' : 'Wait for the download to finish';
  final before = List.of(b.ctl.files);
  capBusy.value = '*';
  try {
    final r = await b.capDeleteAll();
    if (r.ok) {
      final kept = {for (final k in r.kept) k.name};
      final s = App.I.s;
      var named = false;
      for (final f in before) {
        if (!f.ring && !kept.contains(f.name) && s.capNames.remove(capKey(f)) != null) named = true;
      }
      if (named) await s.save();
      await capForgetCopies();
      Capture.I.deletedAll(kept);
      capNamesVer.value++;
    }
    return capDeletedText(b, r);
  } finally {
    capBusy.value = null;
  }
}

/// What Delete all takes from [b], as its list says. [running]: a capture is being written (it stays).
String capDeleteAllWhat(Board b, {bool running = false}) {
  final card = b.ctl.files.where((f) => !f.ring).length;
  final mem = b.ctl.files.any((f) => f.ring);
  final what = [
    if (card == 1) 'the capture file on its card',
    if (card > 1) 'all $card capture files on its card, from every mode',
    if (mem) 'what its memory keeps',
  ];
  final me = thisMachine.replaceFirst('this', 'This');
  return [
    'Every capture off ${b.who} for good${what.isEmpty ? '' : ': ${what.join(', and ')}'}.',
    "$me's copies go too; what you saved to ${PublicFiles.placeName} stays.",
    if (running) 'The capture being written stays.',
  ].join(' ');
}

/// The toast after Delete all.
String capDeletedText(Board b, CapDelResult r) {
  if (r.unsupported) return "${b.whoCap}'s firmware has no Delete all yet: update it (Fleet > Firmware)";
  if (r.error == 'not connected') return 'Could not delete: ${b.who} is not connected';
  if (r.error == 'no answer') return 'No answer from ${b.who}: its list shows what is left';
  if (r.error.isNotEmpty) return 'Could not delete: ${r.error}';
  if (r.deleted == 0 && r.kept.isEmpty && r.failed == 0) return 'No captures to delete';
  final whys = {for (final k in r.kept) k.why};
  return [
    'Deleted ${r.deleted} capture${r.deleted == 1 ? '' : 's'}',
    if (whys.contains('recording') || whys.contains('being written') || whys.contains('being saved')) 'the capture being written stays',
    if (whys.contains('being downloaded')) 'a session being downloaded stays',
    if (r.failed > 0) '${r.failed} the card would not delete',
  ].join('; ');
}

/// The hold's sheet: Rename and Delete, greyed out (with why) for a copy in memory and for the
/// file being written; Delete all, every capture on the board, greyed out while a download runs.
Future<void> capMenu(BuildContext context, Board b, CapFile f, {required String ringTitle, bool recording = false}) async {
  final given = capGiven(f);
  final title = capTitle(f, ringTitle);
  final off = f.ring
      ? "A copy in ${b.who}'s memory: it has no name of its own, and it goes at the next capture or with Delete all."
      : recording
      ? 'Being written: stop the capture first.'
      : null;
  final allOff = switch (capBusy.value) {
    null => null,
    '*' => 'Deleting every capture now.',
    _ => 'A download is running: wait for it to finish.',
  };
  Widget item(String key, IconData icon, String label, Color color, String what) {
    final no = key == 'cap-delete-all' ? allOff : off;
    return ListTile(
      key: ValueKey(key),
      enabled: no == null,
      leading: Icon(icon, color: no == null ? color : C.faint),
      title: Text(label, style: TextStyle(fontFamily: sans, color: no == null ? color : C.faint, fontWeight: FontWeight.w600)),
      subtitle: Text(no ?? what, style: T.meta.copyWith(fontSize: 13)),
      onTap: () => Navigator.pop(context, key),
    );
  }
  final pick = await showSheet<String>(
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
          Padding(
            padding: const EdgeInsets.fromLTRB(20, 4, 20, 0),
            child: Text(capSub(f, recording: recording), style: T.code.copyWith(fontSize: 13)),
          ),
          const SizedBox(height: 8),
          item('cap-rename', Ph.pencilSimple, 'Rename', C.accent, 'The name it is listed, saved and shared by. The card keeps ${f.name}.'),
          item('cap-delete', Ph.trash, 'Delete', C.red, "Off ${b.who}'s card for good."),
          item('cap-delete-all', Ph.trashSimple, 'Delete all', C.red, capDeleteAllWhat(b, running: Capture.I.live || recording)),
        ],
      ),
    ),
  );
  if (!context.mounted) return;
  switch (pick) {
    case 'cap-rename':
      final typed = await askText(context, 'Rename', given.isNotEmpty ? given : f.name.replaceFirst(RegExp(r'\.pcap(ng)?$', caseSensitive: false), ''), hint: 'A name for this capture');
      if (typed != null) await capRename(f, typed);
    case 'cap-delete':
      final ok = await b.capDelete(f.name);
      if (ok) {
        App.I.s.capNames.remove(capKey(f));
        await App.I.s.save();
        capNamesVer.value++;
      }
      App.I.m.toast(ok ? 'Deleted $title' : 'Could not delete $title: ${b.who} is not connected');
    case 'cap-delete-all':
      App.I.m.toast(await capDeleteAll(b));
  }
}
