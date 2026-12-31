// The vendor table in use: who registered a MAC prefix, and the Bluetooth SIG's names for
// company IDs, 16-bit service UUIDs and GAP appearances, so a device's record reads the same with
// no network. The file, and where its lists come from, is lookup_table.dart.
// Two can be here: the one the app carries (assets/lookup.ldb, tool/lookup_table.dart builds
// it), and the one Settings > Vendor table > Update last built on this phone or computer, kept
// in the app's own storage (lookup.ldb in its support folder). The newer of the two is used:
// an update outlives the app's own table until an app carrying a newer one is installed.
// Update runs only on a tap, says what it is doing in plain words, and changes nothing when it
// fails.
import 'dart:async';
import 'dart:io';
import 'dart:isolate';

import 'package:flutter/foundation.dart';
import 'package:flutter/services.dart';
import 'package:http/http.dart' as http;
import 'package:intl/intl.dart';
import 'package:path_provider/path_provider.dart';

import 'lookup_table.dart';
import 'updater.dart' show appVersion;

export 'lookup_table.dart' show Ldb, LookupTable, ldbDay;

class Lookup extends ChangeNotifier {
  Lookup._();
  static final I = Lookup._();
  static const oui = Ldb.oui, company = Ldb.company, uuid16 = Ldb.uuid16, appearance = Ldb.appearance;

  LookupTable? _t;
  bool _stored = false;

  /// The table in use; null before [load] (or with no table at all).
  LookupTable? get table => _t;

  /// The table in use is one Update built here, not the app's own.
  bool get updated => _stored;

  /// The tables are read (a maker looked up before then is not known, not unregistered).
  bool get ready => _t != null;

  /// Where an updated table is kept; null where there is no such place (a test sets its own).
  @visibleForTesting
  static Future<File?> Function() file = () async {
    try {
      return File('${(await getApplicationSupportDirectory()).path}/lookup.ldb');
    } catch (_) {
      return null;
    }
  };

  /// Where a table is built from the lists: off the UI's isolate (the IEEE lists are megabytes
  /// of text). A test builds in place.
  @visibleForTesting
  static Future<Uint8List> Function(LdbInputs) build = (i) => Isolate.run(() => buildLookupTable(i));

  /// The HTTP client Update fetches with (a test's fake network), closed when Update ends.
  @visibleForTesting
  static http.Client Function() client = http.Client.new;

  /// The fewest entries a fetched list may have ([ldbMinimum]; a test's lists are small).
  @visibleForTesting
  static Map<String, int> minimum = ldbMinimum;

  Future<void> load() async {
    LookupTable? own, kept;
    try {
      own = LookupTable.parse(await rootBundle.load('assets/lookup.ldb'));
    } catch (_) {}
    try {
      final f = await file();
      if (f != null && f.existsSync()) kept = LookupTable.fromBytes(f.readAsBytesSync());
    } catch (_) {}
    // the newer: a table that says no date is older than one that does
    final useKept = kept != null && (own == null || !(kept.macDate ?? DateTime(0)).isBefore(own.macDate ?? DateTime(0)));
    _t = useKept ? kept : own;
    _stored = useKept;
    notifyListeners();
  }

  /// Use [t] from now on (a test's own table).
  @visibleForTesting
  void use(LookupTable? t, {bool updated = false}) {
    _t = t;
    _stored = updated;
    notifyListeners();
  }

  String? _get(int table, int key) => _t?.get(table, key);

  /// The registered maker for a MAC, the longest registered block first (a 36- or 28-bit block
  /// over its 24-bit "IEEE Registration Authority"), or null (also null for a random address).
  String? vendor(String mac) => _t?.vendor(mac);

  /// A locally administered (random) address: bit 1 of the first octet.
  static bool randomMac(String mac) {
    final h = mac.replaceAll(RegExp('[^0-9A-Fa-f]'), '');
    return h.length >= 2 && (int.parse(h.substring(0, 2), radix: 16) & 2) != 0;
  }

  String? companyName(int id) => _get(company, id);
  String? uuidName(int id) => _get(uuid16, id);
  String? appearanceName(int v) => _get(appearance, v) ?? _get(appearance, v & ~0x3F);

  // ---------------------------------------------------------------- Update

  /// Update is running.
  bool busy = false;

  /// What Update is doing or did, in plain words; '' before it has run.
  String status = '';

  /// The last run failed (and nothing changed).
  bool failed = false;

  /// How far through the list being fetched, while that is known.
  double? part;

  void _say(String what, double? p) {
    if (what == status && p == part) return;
    status = what;
    part = p;
    notifyListeners();
  }

  static final _n = NumberFormat.decimalPattern('en_US');
  static String count(int n) => _n.format(n);

  /// Fetches the newest lists (IEEE's, else Wireshark's copy of them; the Bluetooth SIG's), builds
  /// a table on this device, keeps it in the app's storage and uses it from now on. Only on a tap;
  /// says how it went in [status], and on any failure leaves the table in use as it was.
  Future<void> update() async {
    if (busy) return;
    busy = true;
    failed = false;
    _say('Starting', null);
    final c = client();
    try {
      final got = await fetchLookupTable(c, version: appVersion, current: _t, progress: _say, build: build, minimum: minimum);
      _say('Saving the table', null);
      final f = await file();
      if (f == null) throw LdbFetchError('this device gave the app nowhere to keep it');
      await f.parent.create(recursive: true);
      final tmp = File('${f.path}.part');
      await tmp.writeAsBytes(got.bytes, flush: true);
      await tmp.rename(f.path);
      _t = got.table;
      _stored = true;
      final t = got.table;
      status = 'Updated: ${count(t.macBlocks)} MAC vendor blocks and ${count(t.companies)} Bluetooth companies, in use now.${[for (final n in got.notes) ' $n.'].join()}';
    } catch (e) {
      failed = true;
      final why = switch (e) {
        LdbFetchError() => '$e',
        FileSystemException(:final osError, :final message) => 'the table could not be saved (${osError?.message ?? message})',
        _ => 'something went wrong ($e)',
      };
      final d = _t?.macDate;
      status = 'Not updated: $why. ${_t == null ? 'There is no vendor table.' : 'The table ${d == null ? 'the app came with' : 'of ${ldbDay(d)}'} stays in use.'}';
    } finally {
      c.close();
      busy = false;
      part = null;
      notifyListeners();
    }
  }
}
