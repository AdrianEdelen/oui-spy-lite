// The microSD card in the connected Recon's own slot: what the Recon says is in it, and the Recon
// formatting it. The app only asks; the Recon does all of it, and goes on when the app is gone
// (firmware: lib/recon_shell/src/sd_fmt.h).
//
//   sdfmt      SDFMT {"state":"none|card|formatting|unknown","card":"64 GB","bytes","on":"FAT32|EXFAT|...",
//              "mounted","used","busy":"CAPTURE RUNNING|...","last","last_s"}, then OK sdfmt: ... or
//              ERR sdfmt: ... (no card in the slot; not now: <why>)
//   sdfmt yes  everything on it goes: SDFMT {"state":"formatting","pct","left_s"} at once and every second,
//              then SDFMT {"state":"done","card","s"} or {"state":"failed","why"}; ERR sdfmt: not now: <why>
//
// Firmware from before it says nothing at all.
import 'dart:async';

class ReconCard {
  /// none, card or formatting; unknown: the Recon could not look; '' nothing said yet.
  String state = '';

  /// Its size, as it is printed on it (64 GB), and what is on it (FAT32, EXFAT, NOTHING ...).
  String size = '', on = '';

  /// The Recon has it in use, with [used] bytes on it when it says.
  bool mounted = false;
  int? used;

  /// Why it cannot be formatted now; '' it can.
  String busy = '';
  int pct = 0, left = 0; // a format under way: per cent, seconds left (0: too early to say)

  /// How a format just ended, until the card is asked about again: done, failed ([why] says), '' none did.
  String ended = '', why = '';

  /// The app had the Recon format it, and has not heard of it yet.
  bool wanted = false;

  /// When it last said anything, and since when it was asked in vain, 0 not (the board's clock).
  double ts = 0, asked = 0;
  Completer<void>? _word;

  bool get formatting => state == 'formatting';
  bool get isIn => state == 'card';

  /// The Recon reads maps from it, and keeps its captures on it.
  bool get good => isIn && mounted;

  /// Asked a good while ago, and nothing ever came back: firmware from before it.
  static const patience = 8.0;
  bool silent(double now) => ts == 0 && asked > 0 && now - asked >= patience;

  /// Its next answer, when that has come whole.
  Future<void> word() => (_word ??= Completer<void>()).future;

  void clear() {
    state = size = on = busy = ended = why = '';
    mounted = wanted = false;
    used = null;
    pct = left = 0;
    ts = asked = 0;
  }

  static int _int(Object? v) => v is num ? v.toInt() : 0;

  void line(Map<String, dynamic> j, double t) {
    ts = t;
    asked = 0;
    final st = '${j['state'] ?? ''}';
    busy = ended = why = '';
    if (j['card'] is String) size = j['card'] as String;
    switch (st) {
      case 'formatting':
        state = st;
        pct = _int(j['pct']).clamp(0, 100);
        left = _int(j['left_s']);
        wanted = false;
      case 'done':
        state = 'card';
        on = 'FAT32';
        mounted = true;
        used = 0;
        wanted = false;
        ended = st;
      case 'failed':
        state = 'unknown'; // (what is in the slot now is for the next ask)
        wanted = false;
        ended = st;
        why = '${j['why'] ?? ''}';
      default:
        state = st;
        if (!isIn) size = '';
        on = isIn ? '${j['on'] ?? ''}' : '';
        mounted = isIn && j['mounted'] == true;
        used = isIn && j['used'] is num ? _int(j['used']) : null;
        busy = '${j['busy'] ?? ''}';
    }
  }

  /// `OK sdfmt: ...` or `ERR sdfmt: ...`, the end of every answer; the line before it has said most of it.
  void answer(String l, double t) {
    ts = t;
    asked = 0;
    final m = _errRe.firstMatch(l);
    if (m != null) {
      final what = m[1]!;
      if (what.startsWith('not now: ')) {
        busy = what.substring(9);
      } else if (wanted && !formatting && !what.startsWith('formatting already')) {
        ended = 'failed'; // (it never began: no line of its own says so)
        why = what;
      }
      wanted = false;
    }
    _word?.complete();
    _word = null;
  }

  static final _errRe = RegExp(r'^ERR sdfmt:?\s*(.*)$');

  // ------------------------------------------------------------------ in words

  /// What is in the slot, in a line.
  String get says {
    if (formatting) return 'Formatting it: $pct%${left > 0 ? ', $leftText left' : ''}';
    if (state == 'none') return 'No card in its slot';
    if (!isIn) return 'The Recon could not look at its card: tap to ask again';
    if (good) {
      final kept = on == 'FAT32' ? 'FAT32' : 'FAT16';
      return used == null ? '$size  ·  $kept' : '$size  ·  $kept  ·  ${used == 0 ? 'empty' : '${_bytes(used!)} on it'}';
    }
    return '$size  ·  ${switch (on) {
      'NOTHING' => 'never formatted',
      'EXFAT' => 'exFAT, which a Recon cannot read',
      'FAT32' || 'FAT16' => '$on, but not laid out so that a Recon can read it',
      'UNKNOWN' || '' => 'nothing a Recon can read',
      _ => '${on == 'NTFS' ? on : on == 'MAC FILES' ? 'a Mac\'s format' : on == 'LINUX FILES' ? 'a Linux format' : on}, which a Recon cannot read',
    }}';
  }

  String get leftText => left < 100 ? '$left s' : '${(left / 60).ceil()} min';

  /// Why it cannot be formatted now.
  String get busyText => switch (busy) {
    '' => '',
    'CAPTURE RUNNING' => 'a capture is running. Stop it first',
    'FILES IN USE' => 'a capture is being saved, sent or deleted',
    'MAPS DOWNLOADING' => 'map tiles are being downloaded',
    _ when busy.startsWith('a capture is being recorded') => 'a capture is running. Stop it first',
    _ => busy == busy.toUpperCase() ? busy.toLowerCase() : busy,
  };

  /// Why the last one failed.
  String get whyText => switch (why) {
    'NO CARD IN' => 'no card is in its slot',
    'CARD PULLED OUT' => 'the card was pulled out',
    'ANOTHER CARD IS IN' => 'another card is in its slot now',
    'CARD TOO SMALL' => 'the card is too small (64 MB at least)',
    'CARD TOO BIG' => 'the card is too big (2 TB at most)',
    'CARD IS READ ONLY' => 'the card takes no writes: it is write protected, or worn out',
    'CARD IS WORN OUT' => 'the card does not keep what is written to it: it is worn out',
    'CARD WENT QUIET' => 'the card stopped answering',
    'NO MEMORY FREE' || 'no memory free' => 'the Recon has no memory free just now: try again in a minute',
    'CARD DOES NOT MOUNT' => 'it was formatted, but the Recon cannot open it: take it out, and put it back in',
    _ => why == why.toUpperCase() ? why.toLowerCase() : why,
  };

  static String _bytes(int b) {
    if (b < 1000000) return 'under 1 MB';
    if (b < 1000000000) return '${(b / 1e6).round()} MB';
    return '${(b / 1e9).toStringAsFixed(1)} GB';
  }
}
