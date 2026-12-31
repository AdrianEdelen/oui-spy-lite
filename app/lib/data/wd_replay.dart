// Store and forward for a board that keeps its wardrive lines (a Recon: oui-spy-recon-blue
// lib/oui_mesh/src/rb_wardrive.cpp). Each WD line it prints ends with its boot id ("boot",
// drawn at random each boot) and its number ("seq": 1, 2, 3 ... each boot), and its TLM says
// the newest number ("wdboot", "wdseq"). The phone keeps, per boot, every number it has had,
// so a line that comes twice (live, then again in a catch-up) is taken once, and what it is
// missing (its link was down, a line was dropped on a busy link, the app was not running) it
// asks the board for with `wd since <boot> <seq> <to>`. The board answers that link alone:
// WDSINCE {from, to, n, lost}, the lines as WDR {..., age} and WDDONE.
//
// The marks are saved with the wardrive (in the same database write as the lines they speak
// for, wardrive_db.dart; wardrive.json without the database), so an app that was killed asks
// for the lines it never saved, and none twice.
//
// A Recon keeps its catches the same way (rb_detlog.cpp): each kept detection or drone report
// is numbered under the same boot id, its TLM says "detboot" and "detseq", and `det since`
// answers DETSINCE, DETR and DETDONE. recon_sync.dart keeps a WdReplay(verb: 'det') a Recon.
import 'dart:math' as math;

/// Every line of one boot the phone has had: all of them up to [upTo], and the runs above it.
class WdMark {
  /// Every line up to this one is in (or gone for good: the board no longer had it).
  int upTo = 0;

  /// Lines above [upTo] that are in, as [first, last] runs, in order, never touching.
  final runs = <List<int>>[];

  /// The newest line the board is known to have (its lines, its TLM, a catch-up's answer).
  int top = 0;

  /// Lines the board no longer had when they were asked for (too old for its log).
  int lost = 0;

  /// When this boot was last heard (the oldest boots are forgotten).
  double used = 0;

  /// More runs than this and the oldest hole is given up (lines dropped one by one for
  /// hours on a link that was always busy).
  static const maxRuns = 2000;

  bool has(int seq) {
    if (seq <= upTo) return true;
    final i = _at(seq);
    return i < runs.length && runs[i][0] <= seq && seq <= runs[i][1];
  }

  /// The first run that ends at seq - 1 or later.
  int _at(int seq) {
    var lo = 0, hi = runs.length;
    while (lo < hi) {
      final mid = (lo + hi) >> 1;
      if (runs[mid][1] < seq - 1) {
        lo = mid + 1;
      } else {
        hi = mid;
      }
    }
    return lo;
  }

  /// Line [seq] came in: true when it is new.
  bool add(int seq) {
    if (seq <= upTo) return false;
    final i = _at(seq);
    if (i < runs.length) {
      final r = runs[i];
      if (r[0] <= seq && seq <= r[1]) return false;
      if (r[1] == seq - 1) {
        r[1] = seq;
        if (i + 1 < runs.length && runs[i + 1][0] == seq + 1) r[1] = runs.removeAt(i + 1)[1];
      } else if (r[0] == seq + 1) {
        r[0] = seq;
      } else {
        runs.insert(i, [seq, seq]);
      }
    } else {
      runs.add([seq, seq]);
    }
    _settle();
    if (runs.length > maxRuns) {
      lost += runs.first[0] - upTo - 1;
      upTo = runs.removeAt(0)[1];
      _settle();
    }
    return true;
  }

  /// Everything up to [n] is in or gone.
  void raise(int n) {
    if (n <= upTo) return;
    upTo = n;
    runs.removeWhere((r) => r[1] <= upTo);
    _settle();
  }

  void _settle() {
    while (runs.isNotEmpty && runs.first[0] <= upTo + 1) {
      upTo = math.max(upTo, runs.removeAt(0)[1]);
    }
  }

  /// The highest line had.
  int get high => runs.isEmpty ? upTo : runs.last[1];

  /// What to ask for next, (after, upTo): the first hole, or with many holes the whole span
  /// (what is already here is skipped); null when nothing is missing.
  (int, int)? hole() {
    if (runs.isEmpty) return top > upTo ? (upTo, top) : null;
    if (runs.length > 8) return (upTo, math.max(top, runs.last[1]));
    return (upTo, runs.first[0] - 1);
  }

  /// Lines the board has that the phone does not (as far as the phone knows).
  int get missing {
    var n = math.max(top, high) - upTo;
    for (final r in runs) {
      n -= r[1] - r[0] + 1;
    }
    return math.max(0, n);
  }

  Map<String, dynamic> toJson() => {'up': upTo, 'runs': runs, 'top': top, 'lost': lost, 'used': used};

  static WdMark fromJson(Map<String, dynamic> j) {
    final m = WdMark()
      ..upTo = _i(j['up'])
      ..top = _i(j['top'])
      ..lost = _i(j['lost'])
      ..used = j['used'] is num ? (j['used'] as num).toDouble() : 0;
    for (final r in (j['runs'] as List? ?? const [])) {
      if (r is List && r.length == 2) m.runs.add([_i(r[0]), _i(r[1])]);
    }
    m.runs.removeWhere((r) => r[1] < r[0] || r[1] <= m.upTo);
    m.runs.sort((a, b) => a[0].compareTo(b[0]));
    m._settle();
    return m;
  }
}

int _i(Object? v) => v is num ? v.toInt() : (v is String ? int.tryParse(v) ?? 0 : 0);

/// The catch-up for the board on the main console (Wardrive keeps one; ReconSync one a Recon,
/// for its catches).
class WdReplay {
  WdReplay({this.verb = 'wd'});

  /// The verb asked with: `wd since` (wardrive lines) or `det since` (catches).
  final String verb;

  /// Per boot id, the lines had.
  final marks = <String, WdMark>{};

  /// The boot the board on the console is on now ('' before a numbered line or its TLM).
  String board = '';

  /// When the board was last heard at all (any numbered line, its TLM, a catch-up line), and
  /// when its last WD line came.
  double seenAt = 0, heardAt = 0;

  /// The `wd since` line in flight ('' when none), when it went, and when its answer last
  /// moved (each line of a catch-up).
  String asked = '';
  double askedAt = 0, activeAt = 0;

  /// Asks in a row that got no answer (the next waits longer).
  int misses = 0;

  /// Lines taken from catch-ups, lines that came twice (skipped), since the app started.
  int replayed = 0, dups = 0;

  static const keepBoots = 8;

  /// An ask with no answer this long is given up (a catch-up's lines keep it alive).
  static const answerS = 12.0;

  /// The board quiet this long: its link is down, and what it hears meanwhile is owed.
  static const quietS = 15.0;

  /// A catch-up is still expected this long after the board's last WD line (its log holds
  /// an hour or more): the wardrive stays open and the phone keeps its own track meanwhile.
  static const holdS = 7200.0;

  WdMark mark(String boot, double now) {
    final m = marks.putIfAbsent(boot, WdMark.new)..used = now;
    if (marks.length > keepBoots) {
      final old = marks.entries.where((e) => e.key != boot).reduce((a, b) => a.value.used <= b.value.used ? a : b);
      marks.remove(old.key);
    }
    return m;
  }

  /// A WD or WDR line of [boot] numbered [seq] came in: true when it is new, false when the
  /// phone had it already. [main]: from the console the wardrive records (the board it asks).
  bool take(String boot, int seq, double now, {bool main = true}) {
    final m = mark(boot, now);
    if (main) {
      board = boot;
      seenAt = math.max(seenAt, now);
      heardAt = math.max(heardAt, now);
    }
    if (seq > m.top) m.top = seq;
    if (m.add(seq)) return true;
    dups++;
    return false;
  }

  /// The board's TLM: its boot and its newest line.
  void tlm(String boot, int newest, double now) {
    if (boot.isEmpty) return;
    board = boot;
    seenAt = math.max(seenAt, now);
    final m = mark(boot, now);
    if (newest > m.top) m.top = newest;
  }

  /// WDSINCE: what the catch-up brings; the lines asked for that the board no longer has are
  /// given up (counted lost).
  void since(Map<String, dynamic> j, double now) {
    final boot = '${j['boot'] ?? ''}';
    if (boot.isEmpty) return;
    board = boot;
    seenAt = math.max(seenAt, now);
    activeAt = now;
    final m = mark(boot, now);
    final from = _i(j['from']), to = _i(j['to']);
    if (from - 1 > m.upTo) {
      m.lost += _i(j['lost']);
      m.raise(from - 1);
    }
    if (to > m.top) m.top = to;
  }

  /// WDDONE: the catch-up ended (lines its log let go meanwhile show as holes, asked for next).
  void done(Map<String, dynamic> j, double now) {
    asked = '';
    misses = 0;
    activeAt = now;
    final boot = '${j['boot'] ?? ''}';
    if (boot.isNotEmpty) seenAt = math.max(seenAt, now);
  }

  /// A line of a catch-up came: the one in flight is alive.
  void moving(double now) => activeAt = now;

  /// The board has lines the phone does not, or a catch-up is under way. Not once several
  /// asks in a row went unanswered: a hole that is not being filled must not hold the
  /// wardrive open (the next answer makes it count again).
  bool get pending {
    if (misses >= 4) return false;
    if (asked.isNotEmpty) return true;
    final m = marks[board];
    return m != null && m.hole() != null;
  }

  /// Lines may be owed: the board went quiet (its link down) within [holdS] of its last WD
  /// line, or it has some the phone does not.
  bool owed(double now) => board.isNotEmpty && heardAt > 0 && now - heardAt < holdS && (pending || now - seenAt > quietS);

  /// The `wd since` line to send now, or null (nothing missing, one in flight, or waiting
  /// after asks that got no answer).
  String? ask(double now) {
    if (board.isEmpty) return null;
    final m = marks[board];
    if (m == null) return null;
    if (asked.isNotEmpty) {
      if (now - math.max(askedAt, activeAt) < answerS) return null;
      asked = '';
      misses++;
    }
    final wait = misses == 0 ? 1.0 : math.min(60.0, 5.0 * (1 << math.min(misses - 1, 4)));
    if (now - askedAt < wait) return null;
    final h = m.hole();
    if (h == null) return null;
    askedAt = now;
    activeAt = 0;
    return asked = '$verb since $board ${h.$1} ${h.$2}';
  }

  /// The app's clock was put right: [at] makes of a time stamped before what it was.
  void redate(double Function(double t) at) {
    seenAt = at(seenAt);
    heardAt = at(heardAt);
    askedAt = at(askedAt);
    activeAt = at(activeAt);
    for (final m in marks.values) {
      m.used = at(m.used);
    }
  }

  /// For the app's health line (phonestat): the lines had in a row of the board's newest, how
  /// many are missing, given up as lost, taken from catch-ups and skipped as had already.
  String get summary {
    final m = marks[board];
    if (m == null) return '${verb}_seq=-';
    return '${verb}_seq=${m.upTo}/${math.max(m.top, m.high)} ${verb}_miss=${m.missing} ${verb}_lost=${m.lost} ${verb}_rp=$replayed ${verb}_dup=$dups';
  }

  Map<String, dynamic> toJson() => {
    'board': board,
    'seen': seenAt,
    'heard': heardAt,
    'boots': {for (final e in marks.entries) e.key: e.value.toJson()},
  };

  /// A saved state in (the app's start): boots it has no marks for yet.
  void loadJson(Map<String, dynamic> j) {
    final b = j['boots'];
    if (b is Map) {
      for (final e in b.entries) {
        if (e.value is Map && !marks.containsKey('${e.key}')) marks['${e.key}'] = WdMark.fromJson((e.value as Map).cast<String, dynamic>());
      }
    }
    if (board.isEmpty) {
      board = '${j['board'] ?? ''}';
      seenAt = j['seen'] is num ? (j['seen'] as num).toDouble() : 0;
      heardAt = j['heard'] is num ? (j['heard'] as num).toDouble() : 0;
    }
  }
}
