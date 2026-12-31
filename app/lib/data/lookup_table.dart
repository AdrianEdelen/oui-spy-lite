// The vendor table: who registered a MAC address's prefix, and the Bluetooth SIG's names (company
// IDs, 16-bit service UUIDs, GAP appearances), in one file read with no network. The app carries
// one (assets/lookup.ldb, built by tool/lookup_table.dart), and Settings > Vendor table builds a
// newer one on the phone or computer from the same lists, with this same code (lookup.dart). Only
// the app reads it. Plain Dart, no Flutter: the tool runs it on a computer.
//
// Where the lists come from. Each is fetched with the User-Agent "OUI-SPY-Recon/<version>
// (vendor table update)" and nothing else: no account, no cookie, nothing about whoever asked.
//   IEEE's public registry listing, standards-oui.ieee.org: MA-L (oui/oui.csv, 24-bit
//   prefixes), MA-M (oui28/mam.csv, 28-bit), MA-S (oui36/oui36.csv, 36-bit) and IAB (iab/iab.csv,
//   36-bit). CID (cid/cid.csv) is left out: a CID is a prefix with the local bit set, and an
//   address with that bit is nearly always a random one, so a CID would put a maker's name on
//   random addresses.
//   If IEEE refuses or cannot be reached: Wireshark's weekly copy of the same registries
//   (wireshark.org/download/automated/data/manuf.gz, published for automated download). Only
//   ever fetched on the phone or computer when IEEE fails; never built into the app.
//   The Bluetooth SIG's assigned numbers, published as YAML at bitbucket.org/bluetooth-SIG/public:
//   company IDs, service and member UUIDs, appearance values. If those cannot be fetched, the
//   Bluetooth names already in use are kept, and the table says from when.
//
// The file, little-endian: a 16-byte header {"OSLD1\n\0\0", u32 count, u32 names offset}, then
// count rows of 16 bytes {u8 table, u8 key bits 32-39, 2 pad, u32 key bits 0-31, u32 name
// offset, u32 name length} sorted by (table, key), then the names (UTF-8, no terminators; each
// name once, rows share it).
// Tables ([Ldb]): 0 about this table, 1 MA-L (24-bit prefix), 2 company ID, 3 16-bit UUID,
// 4 appearance (category << 6 | subcategory; 0 = the category's own name), 5 MA-M (28-bit
// prefix), 6 MA-S and IAB (36-bit prefix, bits 32-35 in the row's second byte).
import 'dart:async';
import 'dart:convert';
import 'dart:io' show HttpException, SocketException, gzip, HandshakeException;
import 'dart:typed_data';

import 'package:http/http.dart' as http;
import 'steady.dart';

/// The tables in the file, and the keys of the about table.
abstract final class Ldb {
  static const about = 0, oui = 1, company = 2, uuid16 = 3, appearance = 4, oui28 = 5, oui36 = 6;

  /// About: when the MAC lists were fetched (ISO 8601, UTC), where from, and the same for the
  /// Bluetooth lists.
  static const macDate = 1, macFrom = 2, btDate = 3, btFrom = 4;

  static const magic = 'OSLD1\n\x00\x00';
}

/// Runs of white space (a no-break space too) as one space, trimmed: IEEE's names carry doubled
/// spaces and no-break spaces.
String tidyName(String s) => s.replaceAll(RegExp(r'\s+'), ' ').trim();

final _hexOnly = RegExp('[^0-9A-Fa-f]');
final _isHex = RegExp(r'^[0-9A-Fa-f]+$');

/// A vendor table, read in place.
class LookupTable {
  LookupTable._(this._b, this._n, this._names) {
    for (var i = 0; i < _n; i++) {
      final t = _b.getUint8(16 + i * 16);
      counts[t] = (counts[t] ?? 0) + 1;
      if (t == Ldb.oui28 || t == Ldb.oui36) _parents.add(_key(i) >> (t == Ldb.oui28 ? 4 : 12));
    }
  }

  final ByteData _b;
  final int _n, _names;

  /// Rows in each table.
  final counts = <int, int>{};

  /// The 24-bit prefixes IEEE splits into 28- and 36-bit blocks (those registered to "IEEE
  /// Registration Authority"): only an address under one of these is looked up past 24 bits.
  final _parents = <int>{};

  /// The table in [b], or null when it is not one (too short, not "OSLD1", rows out of order or
  /// pointing past the end): a broken file is never used.
  static LookupTable? parse(ByteData b) {
    if (b.lengthInBytes < 16) return null;
    for (var i = 0; i < 8; i++) {
      if (b.getUint8(i) != Ldb.magic.codeUnitAt(i)) return null;
    }
    final n = b.getUint32(8, Endian.little), names = b.getUint32(12, Endian.little);
    if (names != 16 + n * 16 || names > b.lengthInBytes) return null;
    final namesLen = b.lengthInBytes - names;
    var last = -1;
    for (var i = 0; i < n; i++) {
      final o = 16 + i * 16;
      final k = b.getUint8(o) << 40 | b.getUint8(o + 1) << 32 | b.getUint32(o + 4, Endian.little);
      final off = b.getUint32(o + 8, Endian.little), len = b.getUint32(o + 12, Endian.little);
      if (k <= last || off + len > namesLen) return null;
      last = k;
    }
    return LookupTable._(b, n, names);
  }

  static LookupTable? fromBytes(Uint8List bytes) => parse(ByteData.sublistView(bytes));

  /// Every row.
  int get length => _n;

  int _key(int i) => _b.getUint8(16 + i * 16 + 1) << 32 | _b.getUint32(16 + i * 16 + 4, Endian.little);

  String _name(int i) {
    final o = 16 + i * 16;
    final off = _b.getUint32(o + 8, Endian.little), len = _b.getUint32(o + 12, Endian.little);
    return utf8.decode(_b.buffer.asUint8List(_b.offsetInBytes + _names + off, len), allowMalformed: true);
  }

  /// The name for [key] in [table], or null.
  String? get(int table, int key) {
    final want = table << 40 | key;
    var lo = 0, hi = _n - 1;
    while (lo <= hi) {
      final mid = (lo + hi) >> 1;
      final o = 16 + mid * 16;
      final k = _b.getUint8(o) << 40 | _b.getUint8(o + 1) << 32 | _b.getUint32(o + 4, Endian.little);
      if (k == want) return _name(mid);
      if (k < want) {
        lo = mid + 1;
      } else {
        hi = mid - 1;
      }
    }
    return null;
  }

  /// The rows of [table], in order: (key, name).
  Iterable<(int, String)> rows(int table) sync* {
    for (var i = 0; i < _n; i++) {
      if (_b.getUint8(16 + i * 16) == table) yield (_key(i), _name(i));
    }
  }

  /// Who registered [mac]'s prefix, the longest registered block first: a 36-bit (MA-S, IAB)
  /// or 28-bit (MA-M) block over the "IEEE Registration Authority" that holds its 24 bits.
  /// Null when nobody has (a random address included). Takes any separators, or none; fewer
  /// than 9 or 7 hex digits look no deeper than they reach.
  String? vendor(String mac) {
    final h = mac.replaceAll(_hexOnly, '');
    if (h.length < 6) return null;
    final p24 = int.parse(h.substring(0, 6), radix: 16);
    if (_parents.contains(p24)) {
      if (h.length >= 9) {
        if (get(Ldb.oui36, int.parse(h.substring(0, 9), radix: 16)) case final v?) return v;
      }
      if (h.length >= 7) {
        if (get(Ldb.oui28, int.parse(h.substring(0, 7), radix: 16)) case final v?) return v;
      }
    }
    return get(Ldb.oui, p24);
  }

  String about(int key) => get(Ldb.about, key) ?? '';

  /// When the MAC lists were fetched; null in a table from before this one said.
  DateTime? get macDate => DateTime.tryParse(about(Ldb.macDate));
  DateTime? get btDate => DateTime.tryParse(about(Ldb.btDate));
  String get macFrom => about(Ldb.macFrom);
  String get btFrom => about(Ldb.btFrom);

  /// MAC blocks of each size: MA-L, MA-M, and MA-S with IAB.
  int get ouis => counts[Ldb.oui] ?? 0;
  int get ouis28 => counts[Ldb.oui28] ?? 0;
  int get ouis36 => counts[Ldb.oui36] ?? 0;
  int get macBlocks => ouis + ouis28 + ouis36;
  int get companies => counts[Ldb.company] ?? 0;
  int get uuids => counts[Ldb.uuid16] ?? 0;

  /// Appearance names: categories and their subcategories.
  int get appearances => counts[Ldb.appearance] ?? 0;
}

/// Writes a table: rows added in any order, the last added for a (table, key) kept.
class LdbBuilder {
  final _rows = <int, String>{}; // table << 40 | key

  void add(int table, int key, String name) {
    assert(key >= 0 && key < 1 << 40);
    final n = tidyName(name);
    if (n.isNotEmpty) _rows[table << 40 | key] = n;
  }

  void addAll(int table, Map<int, String> m) => m.forEach((k, v) => add(table, k, v));

  Uint8List build() {
    final keys = _rows.keys.toList()..sort();
    final names = BytesBuilder(copy: false);
    final at = <String, (int, int)>{};
    final idx = ByteData(keys.length * 16);
    var namesLen = 0;
    for (final (i, k) in keys.indexed) {
      final name = _rows[k]!;
      final (off, len) = at[name] ??= () {
        final b = utf8.encode(name);
        final r = (namesLen, b.length);
        names.add(b);
        namesLen += b.length;
        return r;
      }();
      final o = i * 16;
      idx.setUint8(o, k >> 40);
      idx.setUint8(o + 1, (k >> 32) & 0xFF);
      idx.setUint32(o + 4, k & 0xFFFFFFFF, Endian.little);
      idx.setUint32(o + 8, off, Endian.little);
      idx.setUint32(o + 12, len, Endian.little);
    }
    final head = ByteData(16)
      ..setUint32(8, keys.length, Endian.little)
      ..setUint32(12, 16 + keys.length * 16, Endian.little);
    for (var i = 0; i < 8; i++) {
      head.setUint8(i, Ldb.magic.codeUnitAt(i));
    }
    return (BytesBuilder(copy: false)
          ..add(head.buffer.asUint8List())
          ..add(idx.buffer.asUint8List())
          ..add(names.takeBytes()))
        .takeBytes();
  }
}

// ---------------------------------------------------------------- the lists, as published

/// The rows of a CSV text (RFC 4180: a quoted field may hold commas, doubled quotes and line
/// breaks). Blank lines give no row.
List<List<String>> csvRows(String s) {
  final rows = <List<String>>[];
  var row = <String>[];
  final n = s.length;
  var i = s.startsWith('\uFEFF') ? 1 : 0;
  while (i <= n) {
    // one field, from i
    String field;
    if (i < n && s.codeUnitAt(i) == 0x22) {
      final b = StringBuffer();
      var j = i + 1;
      while (j < n) {
        final q = s.indexOf('"', j);
        if (q < 0) {
          b.write(s.substring(j));
          j = n;
          break;
        }
        b.write(s.substring(j, q));
        if (q + 1 < n && s.codeUnitAt(q + 1) == 0x22) {
          b.write('"');
          j = q + 2;
        } else {
          j = q + 1;
          break;
        }
      }
      // anything between the closing quote and the next comma or line end belongs to it too
      var e = j;
      while (e < n && s.codeUnitAt(e) != 0x2C && s.codeUnitAt(e) != 0x0A && s.codeUnitAt(e) != 0x0D) {
        e++;
      }
      b.write(s.substring(j, e));
      field = b.toString();
      i = e;
    } else {
      var e = i;
      while (e < n && s.codeUnitAt(e) != 0x2C && s.codeUnitAt(e) != 0x0A && s.codeUnitAt(e) != 0x0D) {
        e++;
      }
      field = s.substring(i, e);
      i = e;
    }
    row.add(field);
    if (i < n && s.codeUnitAt(i) == 0x2C) {
      i++;
      continue;
    }
    // the line's end (or the text's)
    if (!(row.length == 1 && row[0].isEmpty)) rows.add(row);
    row = <String>[];
    if (i < n && s.codeUnitAt(i) == 0x0D) i++;
    if (i < n && s.codeUnitAt(i) == 0x0A) i++;
    if (i >= n) break;
  }
  return rows;
}

/// One of IEEE's registry CSVs ("Registry,Assignment,Organization Name,Organization Address"):
/// the blocks of [registry] (MA-L, MA-M, MA-S, IAB), [digits] hex digits each, by prefix. A
/// prefix IEEE lists more than once (080030 and 0001C8, from the early days) names them all.
Map<int, String> ieeeBlocks(String csv, String registry, int digits) {
  final out = <int, String>{};
  for (final r in csvRows(csv)) {
    if (r.length < 3 || r[0].trim() != registry) continue;
    final a = r[1].trim();
    if (a.length != digits || !_isHex.hasMatch(a)) continue;
    final name = tidyName(r[2]);
    if (name.isEmpty) continue;
    final k = int.parse(a, radix: 16);
    final had = out[k];
    out[k] = had == null ? name : (had.split(' / ').contains(name) ? had : '$had / $name');
  }
  return out;
}

/// Wireshark's manuf ("00:1B:C5:00:00/36", a tab, a short name, a tab, the full name; no "/n" =
/// 24 bits): the 24-, 28- and 36-bit blocks by prefix, with the full names.
(Map<int, String>, Map<int, String>, Map<int, String>) manufBlocks(String text) {
  final l = <int, String>{}, m = <int, String>{}, s = <int, String>{};
  for (final line in const LineSplitter().convert(text)) {
    if (line.isEmpty || line.startsWith('#')) continue;
    final cols = line.split('\t');
    if (cols.length < 2) continue;
    var a = cols[0].trim();
    var bits = 24;
    final sl = a.indexOf('/');
    if (sl >= 0) {
      bits = int.tryParse(a.substring(sl + 1)) ?? 0;
      a = a.substring(0, sl);
    }
    final hex = a.replaceAll(_hexOnly, '');
    final name = tidyName(cols.length >= 3 && cols[2].trim().isNotEmpty ? cols[2] : cols[1]);
    if (name.isEmpty) continue;
    final (into, digits) = switch (bits) { 24 => (l, 6), 28 => (m, 7), 36 => (s, 9), _ => (null, 0) };
    if (into != null && hex.length >= digits) into[int.parse(hex.substring(0, digits), radix: 16)] = name;
  }
  return (l, m, s);
}

/// A YAML scalar as written: 'single' ('' is a quote), "double" (backslash escapes) or plain.
String _yamlScalar(String v) {
  v = v.trim();
  if (v.length >= 2 && v.startsWith("'") && v.endsWith("'")) return v.substring(1, v.length - 1).replaceAll("''", "'");
  if (v.length >= 2 && v.startsWith('"') && v.endsWith('"')) {
    return v.substring(1, v.length - 1).replaceAllMapped(RegExp(r'\\(.)'), (m) => switch (m[1]) { 'n' => ' ', 't' => ' ', final c => c! });
  }
  final hash = v.indexOf(' #'); // a plain scalar's comment
  return hash >= 0 ? v.substring(0, hash).trim() : v;
}

/// The Bluetooth SIG's YAML lists of "- [key]: 0x.." then "name: ..." (company_identifiers.yaml
/// with key value, service_uuids.yaml and member_uuids.yaml with key uuid), by number.
Map<int, String> sigPairs(String yaml, String key) {
  final out = <int, String>{};
  for (final m in RegExp('-\\s*$key:\\s*(0x[0-9A-Fa-f]+)\\s*\\n\\s*name:\\s*(.+)').allMatches(yaml)) {
    final name = _yamlScalar(m[2]!);
    if (name.isNotEmpty) out[int.parse(m[1]!.substring(2), radix: 16)] = name;
  }
  return out;
}

/// appearance_values.yaml: each category's name at category << 6, its subcategories' at
/// category << 6 | value.
Map<int, String> sigAppearances(String yaml) {
  final out = <int, String>{};
  for (final block in ('\n$yaml').split(RegExp(r'\n\s*-\s*category:')).skip(1)) {
    final m = RegExp(r'^\s*(0x[0-9A-Fa-f]+)\s*\n\s*name:\s*(.+)').firstMatch(block);
    if (m == null) continue;
    final cat = int.parse(m[1]!.substring(2), radix: 16);
    if (cat >= 1 << 10) continue;
    out[cat << 6] = _yamlScalar(m[2]!);
    for (final e in sigPairs(block, 'value').entries) {
      if (e.key > 0 && e.key < 64) out[cat << 6 | e.key] = e.value;
    }
  }
  return out;
}

// ---------------------------------------------------------------- fetching and building

/// What a table is built from: each list's text as fetched, or the rows kept from the table
/// in use.
class LdbInputs {
  LdbInputs({required this.when, this.ieee = const {}, this.manuf, this.sig = const {}, this.keptBt, this.keptBtDate = '', this.keptBtFrom = '', this.minimum = ldbMinimum});

  /// When the lists were fetched (the table's date).
  final DateTime when;

  /// IEEE's CSVs by registry (MA-L, MA-M, MA-S, IAB), or [manuf] (Wireshark's copy) instead.
  final Map<String, String> ieee;
  final String? manuf;

  /// The Bluetooth SIG's YAMLs by file name, or the Bluetooth rows kept: table -> key -> name.
  final Map<String, String> sig;
  final Map<int, Map<int, String>>? keptBt;
  final String keptBtDate, keptBtFrom;

  /// The fewest entries each list may have ([ldbMinimum]; a test's made-up lists are small).
  final Map<String, int> minimum;
}

/// The smallest lists taken as whole (a cut-off download, or an error page, is not one):
/// about four fifths of each list on 2026-11-30. IAB takes no new blocks.
const ldbMinimum = {'MA-L': 32000, 'MA-M': 5300, 'MA-S': 5800, 'IAB': 4000, 'companies': 3200, 'uuids': 600, 'appearances': 250};

/// A list that came back short: [what] has [got] rows.
class LdbShort implements Exception {
  LdbShort(this.what, this.got);
  final String what;
  final int got;
  @override
  String toString() => '$what came back with $got entries, too few to be the whole list';
}

/// The table [i] makes, checked against [ldbMinimum]. Plain work on text, for an isolate.
Uint8List buildLookupTable(LdbInputs i) {
  final b = LdbBuilder();
  void need(String what, int got, String key) {
    if (got < (i.minimum[key] ?? 0)) throw LdbShort(what, got);
  }

  // the MAC lists: IEEE's own, or Wireshark's copy of them
  final String macFrom;
  if (i.manuf != null) {
    final (l, m, s) = manufBlocks(i.manuf!);
    need("Wireshark's MA-L list", l.length, 'MA-L');
    need("Wireshark's MA-M list", m.length, 'MA-M');
    need("Wireshark's MA-S and IAB list", s.length, 'MA-S');
    b
      ..addAll(Ldb.oui, l)
      ..addAll(Ldb.oui28, m)
      ..addAll(Ldb.oui36, s);
    macFrom = "Wireshark's copy of the IEEE registry";
  } else {
    for (final (reg, table, digits) in const [('MA-L', Ldb.oui, 6), ('MA-M', Ldb.oui28, 7), ('IAB', Ldb.oui36, 9), ('MA-S', Ldb.oui36, 9)]) {
      final got = ieeeBlocks(i.ieee[reg] ?? '', reg, digits);
      need('IEEE $reg list', got.length, reg);
      b.addAll(table, got);
    }
    macFrom = 'IEEE';
  }
  b
    ..add(Ldb.about, Ldb.macDate, _iso(i.when))
    ..add(Ldb.about, Ldb.macFrom, macFrom);

  // the Bluetooth lists: the SIG's, or the ones kept
  if (i.keptBt case final kept?) {
    for (final t in const [Ldb.company, Ldb.uuid16, Ldb.appearance]) {
      b.addAll(t, kept[t] ?? const {});
    }
    if (i.keptBtDate.isNotEmpty) b.add(Ldb.about, Ldb.btDate, i.keptBtDate);
    if (i.keptBtFrom.isNotEmpty) b.add(Ldb.about, Ldb.btFrom, i.keptBtFrom);
  } else {
    final cid = sigPairs(i.sig['company_identifiers.yaml'] ?? '', 'value');
    // member UUIDs, then the SIG's own services over them (lookups.py did the same)
    final uuid = {...sigPairs(i.sig['member_uuids.yaml'] ?? '', 'uuid'), ...sigPairs(i.sig['service_uuids.yaml'] ?? '', 'uuid')};
    final app = sigAppearances(i.sig['appearance_values.yaml'] ?? '');
    need('Bluetooth SIG company list', cid.length, 'companies');
    need('Bluetooth SIG UUID lists', uuid.length, 'uuids');
    need('Bluetooth SIG appearance list', app.length, 'appearances');
    b
      ..addAll(Ldb.company, cid)
      ..addAll(Ldb.uuid16, uuid)
      ..addAll(Ldb.appearance, app)
      ..add(Ldb.about, Ldb.btDate, _iso(i.when))
      ..add(Ldb.about, Ldb.btFrom, 'Bluetooth SIG');
  }
  return b.build();
}

String _iso(DateTime t) => '${t.toUtc().toIso8601String().split('.').first}Z';

/// One list to fetch.
class LdbList {
  const LdbList(this.key, this.what, this.url);

  /// Its name in [LdbInputs] (a registry, or a SIG file's name).
  final String key;

  /// What it is, in a sentence: "the IEEE MA-L list".
  final String what;
  final String url;
}

const ieeeLists = [
  LdbList('MA-L', 'IEEE MA-L list', 'https://standards-oui.ieee.org/oui/oui.csv'),
  LdbList('MA-M', 'IEEE MA-M list', 'https://standards-oui.ieee.org/oui28/mam.csv'),
  LdbList('MA-S', 'IEEE MA-S list', 'https://standards-oui.ieee.org/oui36/oui36.csv'),
  LdbList('IAB', 'IEEE IAB list', 'https://standards-oui.ieee.org/iab/iab.csv'),
];
const manufList = LdbList('manuf', "Wireshark's copy of the IEEE lists", 'https://www.wireshark.org/download/automated/data/manuf.gz');
const sigBase = 'https://bitbucket.org/bluetooth-SIG/public/raw/main/assigned_numbers';
const sigLists = [
  LdbList('company_identifiers.yaml', 'Bluetooth SIG company list', '$sigBase/company_identifiers/company_identifiers.yaml'),
  LdbList('service_uuids.yaml', 'Bluetooth SIG service list', '$sigBase/uuids/service_uuids.yaml'),
  LdbList('member_uuids.yaml', 'Bluetooth SIG member UUID list', '$sigBase/uuids/member_uuids.yaml'),
  LdbList('appearance_values.yaml', 'Bluetooth SIG appearance list', '$sigBase/core/appearance_values.yaml'),
];

/// The User-Agent every fetch says: the app and what for, no more.
String ldbUserAgent(String version) => 'OUI-SPY-Recon/$version (vendor table update)';

/// Why a list could not be fetched, in a sentence.
class LdbFetchError implements Exception {
  LdbFetchError(this.message);
  final String message;
  @override
  String toString() => message;
}

/// Progress, in plain words, and how far through the bytes of the list being fetched (null
/// while that is not known).
typedef LdbProgress = void Function(String what, double? part);

/// What [fetchLookupTable] made: the table, and what it says about how (a list kept from the
/// table in use; the IEEE refusal Wireshark's copy stood in for).
class LdbFetched {
  LdbFetched(this.bytes, this.table, this.notes);
  final Uint8List bytes;
  final LookupTable table;
  final List<String> notes;
}

/// Fetches every list and builds a table from them. Throws [LdbFetchError] (or [LdbShort]) with
/// the reason in plain words, and then nothing has changed.
/// [current]: the table in use, whose Bluetooth names are kept when the SIG's cannot be fetched.
/// [build]: where the table is built (an isolate in the app).
Future<LdbFetched> fetchLookupTable(
  http.Client client, {
  required String version,
  LookupTable? current,
  LdbProgress? progress,
  Future<Uint8List> Function(LdbInputs)? build,
  DateTime Function()? now,
  Duration timeout = const Duration(seconds: 40),
  Map<String, int> minimum = ldbMinimum,
}) async {
  final ua = ldbUserAgent(version);
  final when = (now ?? timeNow)();
  final notes = <String>[];
  const all = [...ieeeLists, ...sigLists];

  // one list, as text; [step] says where in the whole it is
  Future<String> get(LdbList l, String step) async {
    progress?.call('Downloading the ${l.what} ($step)', null);
    final bytes = await _fetch(client, l, ua, timeout, (got, size) {
      final mb = (got / 1048576).toStringAsFixed(1);
      progress?.call('Downloading the ${l.what} ($step): $mb${size == null ? '' : ' of ${(size / 1048576).toStringAsFixed(1)}'} MB', size == null || size == 0 ? null : got / size);
    });
    // a .gz the server already unpacked on the way (Content-Encoding) is read as it is
    final plain = bytes.length > 2 && bytes[0] == 0x1f && bytes[1] == 0x8b ? gzip.decode(bytes) : bytes;
    return utf8.decode(plain, allowMalformed: true);
  }

  String step(LdbList l) => '${all.indexOf(l) + 1} of ${all.length}';

  // IEEE's lists. A list that is not all there (a cut-off file, a page in its place) counts as
  // a failure: on any, Wireshark's copy of them all stands in
  final ieee = <String, String>{};
  String? manuf;
  try {
    for (final l in ieeeLists) {
      final text = await get(l, step(l));
      final rows = '\n${l.key},'.allMatches(text).length; // a row a line; parsed when built
      if (rows < (minimum[l.key] ?? 0)) throw LdbFetchError('the ${l.what} came back incomplete ($rows entries)');
      ieee[l.key] = text;
    }
  } on LdbFetchError catch (e) {
    ieee.clear();
    try {
      manuf = await get(manufList, 'in place of IEEE\'s, which failed');
    } on LdbFetchError catch (e2) {
      throw LdbFetchError('$e; Wireshark\'s copy of the IEEE lists failed too: $e2');
    } on FormatException {
      throw LdbFetchError('$e; Wireshark\'s copy of the IEEE lists was not readable either');
    }
    notes.add('IEEE could not be used ($e), so the MAC vendors are Wireshark\'s copy of the IEEE registry');
  }

  // the Bluetooth SIG's lists, read here as well (they are small) so that one in a shape this
  // cannot read counts as a failure too: on any, the Bluetooth names in use are kept
  final sig = <String, String>{};
  Map<int, Map<int, String>>? kept;
  var keptDate = '', keptFrom = '';
  try {
    for (final l in sigLists) {
      sig[l.key] = await get(l, step(l));
    }
    for (final (what, got, min) in [
      ('Bluetooth SIG company list', sigPairs(sig['company_identifiers.yaml']!, 'value').length, 'companies'),
      ('Bluetooth SIG UUID lists', {...sigPairs(sig['member_uuids.yaml']!, 'uuid'), ...sigPairs(sig['service_uuids.yaml']!, 'uuid')}.length, 'uuids'),
      ('Bluetooth SIG appearance list', sigAppearances(sig['appearance_values.yaml']!).length, 'appearances'),
    ]) {
      if (got < (minimum[min] ?? 0)) throw LdbFetchError('the $what came back with $got entries');
    }
  } on LdbFetchError catch (e) {
    if (current == null || current.companies == 0) throw LdbFetchError('$e, and there are no Bluetooth names to keep');
    kept = {for (final t in const [Ldb.company, Ldb.uuid16, Ldb.appearance]) t: {for (final (k, v) in current.rows(t)) k: v}};
    keptDate = current.about(Ldb.btDate);
    keptFrom = current.btFrom;
    final d = current.btDate;
    notes.add('The Bluetooth names are kept from ${d == null ? 'the table in use' : 'the table of ${ldbDay(d)}'}: $e');
  }

  progress?.call('Building the table', null);
  final inputs = LdbInputs(when: when, ieee: ieee, manuf: manuf, sig: kept == null ? sig : const {}, keptBt: kept, keptBtDate: keptDate, keptBtFrom: keptFrom, minimum: minimum);
  final Uint8List bytes;
  try {
    bytes = await (build ?? (i) async => buildLookupTable(i))(inputs);
  } on LdbShort catch (e) {
    throw LdbFetchError('the $e');
  }
  final t = LookupTable.fromBytes(bytes);
  if (t == null) throw LdbFetchError('the table built did not read back');
  return LdbFetched(bytes, t, notes);
}

/// A date as Settings shows it: 30 Nov 2026.
String ldbDay(DateTime t) {
  const months = ['Jan', 'Feb', 'Mar', 'Apr', 'May', 'Jun', 'Jul', 'Aug', 'Sep', 'Oct', 'Nov', 'Dec'];
  final l = t.toLocal();
  return '${l.day} ${months[l.month - 1]} ${l.year}';
}

Future<Uint8List> _fetch(http.Client c, LdbList l, String ua, Duration timeout, void Function(int got, int? size) onBytes) async {
  final uri = Uri.parse(l.url);
  final http.StreamedResponse r;
  try {
    r = await c.send(http.Request('GET', uri)..headers['User-Agent'] = ua).timeout(timeout);
  } on TimeoutException {
    throw LdbFetchError('${uri.host} did not answer in ${timeout.inSeconds} s');
  } on SocketException catch (e) {
    throw LdbFetchError('${uri.host} could not be reached (${_why(e)})');
  } on HandshakeException {
    throw LdbFetchError('${uri.host} could not be reached securely (its certificate did not check out)');
  } on http.ClientException catch (e) {
    throw LdbFetchError('${uri.host} could not be reached (${e.message})');
  } on HttpException catch (e) {
    throw LdbFetchError('${uri.host} could not be reached (${e.message})');
  }
  if (r.statusCode != 200) {
    unawaited(r.stream.drain<void>().catchError((_) {}));
    throw LdbFetchError(r.statusCode == 418 || r.statusCode == 403 || r.statusCode == 429
        ? '${uri.host} refused the download (HTTP ${r.statusCode})'
        : '${uri.host} answered HTTP ${r.statusCode} for the ${l.what}');
  }
  final out = BytesBuilder(copy: false);
  try {
    await for (final chunk in r.stream.timeout(timeout)) {
      out.add(chunk);
      onBytes(out.length, r.contentLength);
    }
  } on TimeoutException {
    throw LdbFetchError('${uri.host} stopped sending the ${l.what}');
  } on Exception catch (e) {
    throw LdbFetchError('the ${l.what} was cut off (${e is http.ClientException ? e.message : e})');
  }
  if (r.contentLength case final want? when want > 0 && out.length != want) {
    throw LdbFetchError('the ${l.what} was cut off (${out.length} of $want bytes)');
  }
  return out.takeBytes();
}

/// A socket's failure, in a few plain words.
String _why(SocketException e) {
  final m = '${e.message} ${e.osError?.message ?? ''}'.toLowerCase();
  if (m.contains('host lookup') || m.contains('nodename') || m.contains('name or service')) return 'no internet connection, or its name did not look up';
  if (m.contains('unreachable')) return 'no network';
  if (m.contains('refused')) return 'the connection was refused';
  if (m.contains('timed out')) return 'it did not answer';
  return (e.osError?.message ?? e.message).trim();
}
