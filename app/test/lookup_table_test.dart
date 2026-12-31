// The vendor table (lib/data/lookup_table.dart, lib/data/lookup.dart). Made-up registries of
// every size (24-bit MA-L, 28-bit MA-M, 36-bit MA-S and IAB) built into a table and read back,
// the longest registered block winning over its "IEEE Registration Authority" parent; the lists
// in their own shapes (IEEE's CSV, Wireshark's manuf, the Bluetooth SIG's YAML); the fetch
// saying only what is asking, falling back to Wireshark's copy when IEEE refuses and keeping the
// Bluetooth names when the SIG cannot be had; and the app's table: the newer of its own and an
// updated one, and Update keeping what it built, or changing nothing when it fails.
import 'dart:async';
import 'dart:convert';
import 'dart:io';
import 'dart:typed_data';

import 'package:flutter_test/flutter_test.dart';
import 'package:http/http.dart' as http;
import 'package:http/testing.dart';
import 'package:ouispy_mesh/data/lookup.dart';
import 'package:ouispy_mesh/data/lookup_table.dart';

/// Made-up lists are small: every list may be.
const tiny = {'MA-L': 1, 'MA-M': 1, 'MA-S': 1, 'IAB': 1, 'companies': 1, 'uuids': 1, 'appearances': 1};

String _crlf(List<String> lines) => '${lines.join('\r\n')}\r\n';
const _head = 'Registry,Assignment,Organization Name,Organization Address';

// made-up prefixes: F0E1D2, 0C1D2E and 5C4B3A held by the registration authority and split
// further; 9C8B7A a maker's own; 080030 listed twice, as IEEE lists it
final maL = _crlf([
  _head,
  'MA-L,F0E1D2,IEEE Registration Authority,"445 Hoes Lane  Piscataway  NJ  US  08554 "',
  'MA-L,0C1D2E,IEEE Registration Authority,',
  'MA-L,5C4B3A,IEEE Registration Authority,445 Hoes Lane Piscataway NJ US 08554',
  'MA-L,9C8B7A,"Plain  Maker,\u00a0Inc.","1 Made Up Road, Nowhere"',
  'MA-L,080030,FIRST HOLDER,',
  'MA-L,080030,SECOND HOLDER,',
]);
final maM = _crlf([_head, 'MA-M,F0E1D2A,Twenty Eight Ltd,"Street 1, Town"']);
final maS = _crlf([_head, 'MA-S,F0E1D2B5C,"Thirty ""Six"" GmbH",Somewhere', 'MA-S,0C1D2E001,Low Bits AB,']);
final iab = _crlf([_head, 'IAB,5C4B3A123,Old Block Co,"Line one\nline two"']);

const companies = '''
# a comment, as the SIG's files open with
company_identifiers:

  - value: 0x004C
    name: 'Made Up Fruit, Inc.'

  - value: 0x1234
    name: "Xi'an Made Up Co., Ltd."

  - value: 0x1235
    name: 'O''Brien Labs'
''';
const services = '''
uuids:
 - uuid: 0x1800
   name: GAP
   id: org.bluetooth.service.gap
 - uuid: 0x180F
   name: Battery
   id: org.bluetooth.service.battery_service
''';
const members = '''
uuids:
 - uuid: 0xFEFD
   name: "Made Up, Inc."
 - uuid: 0x180F
   name: A member's clash with a service
''';
const appearances = '''
appearance_values:
 - category: 0x000
   name: Unknown
 - category: 0x003
   name: Watch
   subcategory:
    - value: 0x01
      name: Sports Watch
    - value: 0x02
      name: Smartwatch
''';

final manuf = [
  '# Wireshark\'s manuf, made up',
  '#',
  'F0:E1:D2\tIeeeRegistr\tIEEE Registration Authority',
  'F0:E1:D2:A0/28\tTwentyEight\tTwenty Eight Ltd',
  'F0:E1:D2:B5:C0/36\tThirtySix\tThirty Six GmbH',
  '9C:8B:7A   \tPlainMaker\tPlain Maker, Inc. (Wireshark)',
  '00:00:01\tShortOnly',
].join('\n');

final when = DateTime.utc(2026, 11, 30, 19, 1, 24);

Uint8List _build({String? withManuf}) => buildLookupTable(LdbInputs(
  when: when,
  ieee: withManuf != null ? const {} : {'MA-L': maL, 'MA-M': maM, 'MA-S': maS, 'IAB': iab},
  manuf: withManuf,
  sig: const {'company_identifiers.yaml': companies, 'service_uuids.yaml': services, 'member_uuids.yaml': members, 'appearance_values.yaml': appearances},
  minimum: tiny,
));

/// A table as the app carried it up to 0.2.285: tables 1-4, no about rows, no date.
Uint8List _oldTable(Map<(int, int), String> rows) {
  final keys = rows.keys.toList()..sort((a, b) => a.$1 != b.$1 ? a.$1.compareTo(b.$1) : a.$2.compareTo(b.$2));
  final idx = ByteData(keys.length * 16), names = BytesBuilder();
  for (final (i, k) in keys.indexed) {
    final nb = utf8.encode(rows[k]!);
    idx
      ..setUint8(i * 16, k.$1)
      ..setUint32(i * 16 + 4, k.$2, Endian.little)
      ..setUint32(i * 16 + 8, names.length, Endian.little)
      ..setUint32(i * 16 + 12, nb.length, Endian.little);
    names.add(nb);
  }
  final head = ByteData(16)
    ..setUint32(8, keys.length, Endian.little)
    ..setUint32(12, 16 + keys.length * 16, Endian.little);
  final out = BytesBuilder()
    ..add(utf8.encode('OSLD1\n'))
    ..add([0, 0])
    ..add(head.buffer.asUint8List(8))
    ..add(idx.buffer.asUint8List())
    ..add(names.takeBytes());
  return out.takeBytes();
}

/// A fake network: each URL's answer, every request kept.
class _Net {
  _Net(this.answers);
  final Map<String, FutureOr<http.Response> Function()> answers;
  final asked = <http.Request>[];
  MockClient get client => MockClient((r) async {
    asked.add(r);
    final a = answers[r.url.toString()];
    return a == null ? http.Response('not here', 404) : await a();
  });
}

Map<String, FutureOr<http.Response> Function()> _good() => {
  'https://standards-oui.ieee.org/oui/oui.csv': () => http.Response.bytes(utf8.encode(maL), 200),
  'https://standards-oui.ieee.org/oui28/mam.csv': () => http.Response.bytes(utf8.encode(maM), 200),
  'https://standards-oui.ieee.org/oui36/oui36.csv': () => http.Response.bytes(utf8.encode(maS), 200),
  'https://standards-oui.ieee.org/iab/iab.csv': () => http.Response.bytes(utf8.encode(iab), 200),
  '$sigBase/company_identifiers/company_identifiers.yaml': () => http.Response.bytes(utf8.encode(companies), 200),
  '$sigBase/uuids/service_uuids.yaml': () => http.Response.bytes(utf8.encode(services), 200),
  '$sigBase/uuids/member_uuids.yaml': () => http.Response.bytes(utf8.encode(members), 200),
  '$sigBase/core/appearance_values.yaml': () => http.Response.bytes(utf8.encode(appearances), 200),
};

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();

  group('the table', () {
    final f = _build();
    final t = LookupTable.fromBytes(f)!;

    test('the longest registered block names the maker: 36-bit, then 28-bit, then 24-bit', () {
      expect(t.vendor('F0:E1:D2:B5:C0:01'), 'Thirty "Six" GmbH', reason: '36-bit MA-S F0E1D2B5C');
      expect(t.vendor('F0:E1:D2:A0:00:01'), 'Twenty Eight Ltd', reason: '28-bit MA-M F0E1D2A');
      expect(t.vendor('F0:E1:D2:AF:FF:FF'), 'Twenty Eight Ltd', reason: 'the far end of the MA-M block');
      expect(t.vendor('F0:E1:D2:B5:D0:01'), 'IEEE Registration Authority', reason: 'no block registered past 24 bits: the parent');
      expect(t.vendor('0C:1D:2E:00:1F:FF'), 'Low Bits AB', reason: '36-bit key with nothing over 32 bits');
      expect(t.vendor('5C:4B:3A:12:34:56'), 'Old Block Co', reason: 'IAB, 36-bit');
      expect(t.vendor('9C:8B:7A:00:00:00'), 'Plain Maker, Inc.', reason: 'a 24-bit maker; spaces tidied');
      expect(t.vendor('08:00:30:01:02:03'), 'FIRST HOLDER / SECOND HOLDER', reason: 'a prefix IEEE lists twice names both');
      expect(t.vendor('12:34:56:78:9A:BC'), isNull);
    });

    test('any spelling of an address, and a short one looks no deeper than it reaches', () {
      expect(t.vendor('f0e1d2b5c'), 'Thirty "Six" GmbH');
      expect(t.vendor('F0-E1-D2-B5-C0-01'), 'Thirty "Six" GmbH');
      expect(t.vendor('F0E1.D2B5.C001'), 'Thirty "Six" GmbH');
      expect(t.vendor('F0-E1-D2-A'), 'Twenty Eight Ltd', reason: '7 hex digits reach the 28-bit block');
      expect(t.vendor('F0:E1:D2:B5'), 'IEEE Registration Authority', reason: '8 digits: no 36-bit block, no 28-bit F0E1D2B');
      expect(t.vendor('F0:E1:D2'), 'IEEE Registration Authority');
      expect(t.vendor('F0:E1'), isNull);
      expect(t.vendor(''), isNull);
    });

    test('Bluetooth names: companies, services over members, appearances with their category', () {
      expect(t.get(Ldb.company, 0x004C), 'Made Up Fruit, Inc.');
      expect(t.get(Ldb.company, 0x1234), "Xi'an Made Up Co., Ltd.");
      expect(t.get(Ldb.company, 0x1235), "O'Brien Labs", reason: "YAML's '' is one quote");
      expect(t.get(Ldb.uuid16, 0x180F), 'Battery', reason: "the SIG's own service over a member's");
      expect(t.get(Ldb.uuid16, 0xFEFD), 'Made Up, Inc.');
      expect(t.get(Ldb.appearance, 3 << 6), 'Watch');
      expect(t.get(Ldb.appearance, 3 << 6 | 2), 'Smartwatch');
      expect(t.get(Ldb.appearance, 0), 'Unknown');
      expect((t.companies, t.uuids, t.appearances), (3, 3, 4));
    });

    test('counts, and when and where from', () {
      expect((t.ouis, t.ouis28, t.ouis36, t.macBlocks), (5, 1, 3, 9));
      expect(t.macDate, when);
      expect(t.btDate, when);
      expect(t.macFrom, 'IEEE');
      expect(t.btFrom, 'Bluetooth SIG');
    });

    test('each name once in the file, the rows sharing it', () {
      expect('IEEE Registration Authority'.allMatches(latin1.decode(f)).length, 1);
    });

    test('a table from before (no 28- or 36-bit blocks, no date) still reads', () {
      final old = LookupTable.fromBytes(_oldTable({(1, 0x9C8B7A): 'Plain Maker, Inc.', (1, 0xF0E1D2): 'IEEE Registration Authority', (2, 0x004C): 'Made Up Fruit, Inc.'}))!;
      expect(old.vendor('9C:8B:7A:01:02:03'), 'Plain Maker, Inc.');
      expect(old.vendor('F0:E1:D2:B5:C0:01'), 'IEEE Registration Authority', reason: 'all it knows');
      expect(old.get(Ldb.company, 0x4C), 'Made Up Fruit, Inc.');
      expect(old.macDate, isNull);
      expect((old.ouis, old.ouis28, old.ouis36), (2, 0, 0));
    });

    test('a broken file is never used', () {
      expect(LookupTable.fromBytes(Uint8List(0)), isNull);
      expect(LookupTable.fromBytes(Uint8List.fromList([...utf8.encode('OSLD2\n'), ...f.sublist(6)])), isNull, reason: 'not OSLD1');
      expect(LookupTable.fromBytes(f.sublist(0, f.length - 3)), isNull, reason: 'the names cut off');
      expect(LookupTable.fromBytes(f.sublist(0, 16 + 16 * 3)), isNull, reason: 'the rows cut off');
      final swapped = Uint8List.fromList(f);
      final a = swapped.sublist(16 + 16 * 2, 16 + 16 * 3), z = swapped.sublist(16 + 16 * 3, 16 + 16 * 4);
      swapped
        ..setRange(16 + 16 * 2, 16 + 16 * 3, z)
        ..setRange(16 + 16 * 3, 16 + 16 * 4, a);
      expect(LookupTable.fromBytes(swapped), isNull, reason: 'rows out of order');
    });
  });

  group('the lists, in their own shapes', () {
    test("CSV: quoted commas, doubled quotes, line breaks in quotes, CRLF, a byte-order mark, blank lines", () {
      expect(csvRows('\uFEFFa,"b,c","d ""e"""\r\n\r\n1,2,"x\ny"\n3,,\n4'), [
        ['a', 'b,c', 'd "e"'],
        ['1', '2', 'x\ny'],
        ['3', '', ''],
        ['4'],
      ]);
      expect(csvRows(''), isEmpty);
    });

    test("IEEE's: only the registry asked for, only well-formed prefixes", () {
      final got = ieeeBlocks(_crlf([_head, 'MA-L,ABCDEF,Right One,', 'MA-M,ABCDEF1,Wrong Registry,', 'MA-L,ABCDEZ,Not Hex,', 'MA-L,ABCD,Too Short,', 'MA-L,123456,,']), 'MA-L', 6);
      expect(got, {0xABCDEF: 'Right One'});
    });

    test("Wireshark's manuf: 24, 28 and 36 bits, its full names, the short one when it has no other", () {
      final (l, m, s) = manufBlocks(manuf);
      expect(l, {0xF0E1D2: 'IEEE Registration Authority', 0x9C8B7A: 'Plain Maker, Inc. (Wireshark)', 0x000001: 'ShortOnly'});
      expect(m, {0xF0E1D2A: 'Twenty Eight Ltd'});
      expect(s, {0xF0E1D2B5C: 'Thirty Six GmbH'});
    });

    test("the SIG's YAML: quoted every way, appearances by category and value", () {
      expect(sigPairs(companies, 'value'), {0x4C: 'Made Up Fruit, Inc.', 0x1234: "Xi'an Made Up Co., Ltd.", 0x1235: "O'Brien Labs"});
      expect(sigAppearances(appearances), {0: 'Unknown', 192: 'Watch', 193: 'Sports Watch', 194: 'Smartwatch'});
    });

    test('a list that comes back short is refused, never built', () {
      expect(
        () => buildLookupTable(LdbInputs(when: when, ieee: {'MA-L': maL, 'MA-M': maM, 'MA-S': maS, 'IAB': iab}, sig: const {}, minimum: tiny)),
        throwsA(isA<LdbShort>().having((e) => '$e', 'says', contains('Bluetooth SIG company list came back with 0 entries'))),
      );
      expect(() => buildLookupTable(LdbInputs(when: when, ieee: {'MA-L': maL})), throwsA(isA<LdbShort>()), reason: 'the real minimums');
    });
  });

  group('the fetch', () {
    test('every list from IEEE and the SIG, saying only what is asking', () async {
      final net = _Net(_good());
      final said = <String>[];
      final got = await fetchLookupTable(net.client, version: '9.9.9', progress: (w, _) => said.add(w), now: () => when, minimum: tiny);
      expect([for (final r in net.asked) '${r.url}'], [for (final l in [...ieeeLists, ...sigLists]) l.url]);
      for (final r in net.asked) {
        expect(r.method, 'GET');
        expect(r.headers['user-agent'], 'OUI-SPY-Recon/9.9.9 (vendor table update)');
        expect(r.headers.keys.map((k) => k.toLowerCase()).toSet(), {'user-agent'}, reason: 'nothing about anyone: no cookie, no account, no other header');
        expect(r.bodyBytes, isEmpty);
      }
      expect(got.notes, isEmpty);
      expect(got.table.vendor('F0:E1:D2:B5:C0:01'), 'Thirty "Six" GmbH');
      expect(got.table.macFrom, 'IEEE');
      expect(said.first, 'Downloading the IEEE MA-L list (1 of 8)');
      expect(said, contains('Downloading the Bluetooth SIG appearance list (8 of 8)'));
      expect(said.last, 'Building the table');
      expect(said.any((s) => RegExp(r'^Downloading the IEEE MA-M list \(2 of 8\): \d+\.\d of \d+\.\d MB$').hasMatch(s)), isTrue, reason: 'how far, while it comes');
    });

    test("IEEE refuses: Wireshark's copy of its lists instead, and the table says so", () async {
      final answers = _good();
      answers['https://standards-oui.ieee.org/oui28/mam.csv'] = () => http.Response('I am a teapot', 418);
      answers[manufList.url] = () => http.Response.bytes(gzip.encode(utf8.encode(manuf)), 200);
      final net = _Net(answers);
      final got = await fetchLookupTable(net.client, version: '9.9.9', now: () => when, minimum: tiny);
      expect(net.asked.map((r) => '${r.url}'), contains(manufList.url));
      expect(got.table.macFrom, "Wireshark's copy of the IEEE registry");
      expect(got.table.vendor('F0:E1:D2:B5:C0:01'), 'Thirty Six GmbH');
      expect(got.table.vendor('F0:E1:D2:A0:00:01'), 'Twenty Eight Ltd');
      expect(got.notes.single, contains('standards-oui.ieee.org refused the download (HTTP 418)'));
      expect(net.asked.every((r) => r.headers['user-agent'] == 'OUI-SPY-Recon/9.9.9 (vendor table update)'), isTrue);
    });

    test('an IEEE list that is not all there (a page in its place) is a failure too', () async {
      final answers = _good();
      answers['https://standards-oui.ieee.org/oui/oui.csv'] = () => http.Response('<html>Please wait</html>', 200);
      answers[manufList.url] = () => http.Response(manuf, 200); // and served unpacked
      final got = await fetchLookupTable(_Net(answers).client, version: '9.9.9', now: () => when, minimum: tiny);
      expect(got.table.macFrom, "Wireshark's copy of the IEEE registry");
      expect(got.notes.single, contains('the IEEE MA-L list came back incomplete (0 entries)'));
    });

    test('IEEE and Wireshark both out of reach: a plain reason, nothing built', () async {
      final answers = _good();
      answers['https://standards-oui.ieee.org/oui/oui.csv'] = () => http.Response('no', 418);
      answers[manufList.url] = () => throw const SocketException("Failed host lookup: 'www.wireshark.org'");
      await expectLater(
        fetchLookupTable(_Net(answers).client, version: '9.9.9', minimum: tiny),
        throwsA(isA<LdbFetchError>().having((e) => '$e', 'says', allOf(contains('standards-oui.ieee.org refused the download (HTTP 418)'), contains("Wireshark's copy of the IEEE lists failed too"), contains('www.wireshark.org could not be reached (no internet connection, or its name did not look up)')))),
      );
    });

    test('a server that never answers', () async {
      final answers = _good();
      answers['https://standards-oui.ieee.org/oui/oui.csv'] = () => Completer<http.Response>().future;
      answers[manufList.url] = () => Completer<http.Response>().future;
      await expectLater(
        fetchLookupTable(_Net(answers).client, version: '9.9.9', minimum: tiny, timeout: const Duration(seconds: 1)),
        throwsA(isA<LdbFetchError>().having((e) => '$e', 'says', allOf(contains('standards-oui.ieee.org did not answer in 1 s'), contains('www.wireshark.org did not answer in 1 s')))),
      );
    });

    test("the SIG's lists out of reach: the Bluetooth names in use are kept, and from when", () async {
      final current = LookupTable.fromBytes(buildLookupTable(LdbInputs(
        when: DateTime.utc(2026, 10, 5, 12),
        ieee: {'MA-L': maL, 'MA-M': maM, 'MA-S': maS, 'IAB': iab},
        sig: const {'company_identifiers.yaml': companies, 'service_uuids.yaml': services, 'member_uuids.yaml': members, 'appearance_values.yaml': appearances},
        minimum: tiny,
      )))!;
      final answers = _good();
      answers['$sigBase/uuids/member_uuids.yaml'] = () => http.Response('busy', 503);
      final got = await fetchLookupTable(_Net(answers).client, version: '9.9.9', current: current, now: () => when, minimum: tiny);
      expect(got.table.macDate, when, reason: 'the MAC lists are new');
      expect(got.table.btDate, DateTime.utc(2026, 10, 5, 12), reason: 'the Bluetooth names say they are older');
      expect(got.table.get(Ldb.company, 0x1235), "O'Brien Labs");
      expect(got.table.get(Ldb.appearance, 194), 'Smartwatch');
      expect(got.notes.single, allOf(contains('The Bluetooth names are kept from the table of 5 Oct 2026'), contains('bitbucket.org answered HTTP 503')));

      // with none to keep: no table
      await expectLater(fetchLookupTable(_Net(answers).client, version: '9.9.9', minimum: tiny), throwsA(isA<LdbFetchError>()));
    });
  });

  group("the app's table", () {
    late Directory tmp;
    late File kept;
    setUp(() {
      tmp = Directory.systemTemp.createTempSync('lookup');
      kept = File('${tmp.path}/lookup.ldb');
      Lookup.file = () async => kept;
      Lookup.build = (i) async => buildLookupTable(i);
      Lookup.minimum = tiny;
    });
    tearDown(() async {
      Lookup.client = http.Client.new;
      Lookup.minimum = ldbMinimum;
      Lookup.I.status = '';
      Lookup.I.failed = false;
      tmp.deleteSync(recursive: true);
      Lookup.file = () async => null;
      await Lookup.I.load();
    });

    test("the one it carries: every registry, dated, and a block past 24 bits names its own maker", () async {
      await Lookup.I.load();
      final t = Lookup.I.table!;
      expect(Lookup.I.updated, isFalse);
      expect(t.macFrom, 'IEEE');
      expect(t.btFrom, 'Bluetooth SIG');
      expect(t.macDate, isNotNull);
      for (final (what, got, min) in [('MA-L', t.ouis, 'MA-L'), ('MA-M', t.ouis28, 'MA-M'), ('MA-S and IAB', t.ouis36, 'MA-S'), ('companies', t.companies, 'companies'), ('UUIDs', t.uuids, 'uuids'), ('appearances', t.appearances, 'appearances')]) {
        expect(got, greaterThanOrEqualTo(ldbMinimum[min]!), reason: what);
      }
      String mac(int prefix, int digits) => prefix.toRadixString(16).padLeft(digits, '0').padRight(12, '0').replaceAllMapped(RegExp('..'), (m) => '${m[0]}:').substring(0, 17);
      for (final (table, digits) in [(Ldb.oui36, 9), (Ldb.oui28, 7)]) {
        final (k, name) = t.rows(table).first;
        expect(Lookup.I.vendor(mac(k, digits)), name, reason: 'its own maker, not its parent');
        expect(Lookup.I.vendor((k >> (digits == 9 ? 12 : 4)).toRadixString(16).padLeft(6, '0')), 'IEEE Registration Authority', reason: 'its 24 bits alone: the parent');
      }
    });

    test('the newer of its own and an updated one; a broken one never', () async {
      final own = LookupTable.fromBytes(File('assets/lookup.ldb').readAsBytesSync())!;
      // an older one kept: the app's own
      kept.writeAsBytesSync(buildLookupTable(LdbInputs(when: DateTime.utc(2020), ieee: {'MA-L': maL, 'MA-M': maM, 'MA-S': maS, 'IAB': iab}, sig: const {'company_identifiers.yaml': companies, 'service_uuids.yaml': services, 'member_uuids.yaml': members, 'appearance_values.yaml': appearances}, minimum: tiny)));
      await Lookup.I.load();
      expect(Lookup.I.updated, isFalse);
      expect(Lookup.I.table!.macDate, own.macDate);
      // a newer one: it
      kept.writeAsBytesSync(buildLookupTable(LdbInputs(when: DateTime.utc(2099), ieee: {'MA-L': maL, 'MA-M': maM, 'MA-S': maS, 'IAB': iab}, sig: const {'company_identifiers.yaml': companies, 'service_uuids.yaml': services, 'member_uuids.yaml': members, 'appearance_values.yaml': appearances}, minimum: tiny)));
      await Lookup.I.load();
      expect(Lookup.I.updated, isTrue);
      expect(Lookup.I.vendor('F0:E1:D2:B5:C0:01'), 'Thirty "Six" GmbH');
      // a broken one: the app's own
      kept.writeAsBytesSync(Uint8List.fromList(utf8.encode('OSLD1\n\x00\x00 not a table')));
      await Lookup.I.load();
      expect(Lookup.I.updated, isFalse);
      expect(Lookup.I.table!.macDate, own.macDate);
    });

    test('Update: fetched, built, kept in its storage and used now and after a restart', () async {
      await Lookup.I.load();
      final net = _Net(_good());
      Lookup.client = () => net.client;
      final said = <String>[];
      void hear() => said.add(Lookup.I.status);
      Lookup.I.addListener(hear);
      addTearDown(() => Lookup.I.removeListener(hear));
      final run = Lookup.I.update();
      expect(Lookup.I.busy, isTrue);
      await Lookup.I.update(); // a second tap while it runs: nothing more
      await run;
      expect(net.asked, hasLength(8), reason: 'one fetch of each list');
      expect(net.asked.first.headers['user-agent'], startsWith('OUI-SPY-Recon/'));
      expect(Lookup.I.busy, isFalse);
      expect(Lookup.I.failed, isFalse);
      expect(Lookup.I.updated, isTrue);
      expect(Lookup.I.vendor('F0:E1:D2:A0:00:01'), 'Twenty Eight Ltd');
      expect(Lookup.I.status, 'Updated: 9 MAC vendor blocks and 3 Bluetooth companies, in use now.');
      expect(said, containsAllInOrder(['Starting', 'Downloading the IEEE MA-L list (1 of 8)', 'Building the table', 'Saving the table']));
      expect(LookupTable.fromBytes(kept.readAsBytesSync())!.vendor('F0:E1:D2:B5:C0:01'), 'Thirty "Six" GmbH', reason: 'kept in its storage');
      expect(File('${kept.path}.part').existsSync(), isFalse);

      // the next launch: the updated table, it being newer than the app's own
      Lookup.I.use(null);
      await Lookup.I.load();
      expect(Lookup.I.updated, isTrue);
      expect(Lookup.I.vendor('5C:4B:3A:12:34:56'), 'Old Block Co');
    });

    test('Update that fails: says why in plain words, and the table in use stays', () async {
      await Lookup.I.load();
      final before = Lookup.I.table;
      final answers = _good();
      answers['https://standards-oui.ieee.org/oui/oui.csv'] = () => throw const SocketException("Failed host lookup: 'standards-oui.ieee.org'");
      answers[manufList.url] = () => throw const SocketException("Failed host lookup: 'www.wireshark.org'");
      Lookup.client = () => _Net(answers).client;
      await Lookup.I.update();
      expect(Lookup.I.failed, isTrue);
      expect(identical(Lookup.I.table, before), isTrue);
      expect(Lookup.I.updated, isFalse);
      expect(kept.existsSync(), isFalse);
      expect(
        Lookup.I.status,
        "Not updated: standards-oui.ieee.org could not be reached (no internet connection, or its name did not look up); Wireshark's copy of the IEEE lists failed too: "
        'www.wireshark.org could not be reached (no internet connection, or its name did not look up). The table of ${ldbDay(before!.macDate!)} stays in use.',
      );
    });
  });
}
