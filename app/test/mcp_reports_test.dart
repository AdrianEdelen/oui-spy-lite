// Reports and intel on the MCP tab (data/mcp_reports.dart, data/mcp_intel.dart): reports come
// on their schedule (every few hours, or daily at a time) and wait while MCP is off; each covers
// the window since the last, from the granted data only, no position without LOCATION; intel
// reads everything the app knows of a device but where it was, needs DEVICES, and enriches new
// alerts by itself only when switched on, within its rate.
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/blue_modes.dart';
import 'package:ouispy_mesh/data/mcp.dart';
import 'package:ouispy_mesh/data/mcp_app_tools.dart';
import 'package:ouispy_mesh/data/mcp_grants.dart';
import 'package:ouispy_mesh/data/mcp_intel.dart';
import 'package:ouispy_mesh/data/mcp_llm.dart';
import 'package:ouispy_mesh/data/mcp_reports.dart';
import 'package:ouispy_mesh/data/mcp_settings.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/probes.dart';
import 'package:ouispy_mesh/data/wardrive.dart';
import 'package:shared_preferences/shared_preferences.dart';

/// A model that answers each call with [answer], and keeps what it was given.
class Echo extends LlmProvider {
  Echo([this.answer = 'All quiet.']) : super('qwen3:8b');
  String answer;
  final given = <String>[];
  final systems = <String>[];
  bool fail = false;
  @override
  LlmKind get kind => LlmKind.ollama;
  @override
  Future<LlmReply> send(String system, List<Turn> history, List<McpTool> tools) async {
    systems.add(system);
    given.add((history.last as UserTurn).text);
    if (fail) throw LlmError('Ollama answered 500: down');
    return LlmReply(answer, const [], kind: kind, stop: 'stop');
  }

  @override
  Future<List<String>> models() async => const [];
  @override
  Future<String> check() async => '';
}

McpAccess granting(Set<String> keys, {bool on = true}) {
  final a = McpAccess()..on = on;
  for (final k in keys) {
    a.grants[k] = true;
  }
  return a;
}

/// A day of the app's data: a device and its alert, a probing phone, a drone with its pilot.
Model seen(double now) {
  final m = Model();
  m.targets['00:25:DF:11:22:33'] = Target('00:25:DF:11:22:33')
    ..name = 'Axon Body 4'
    ..descr = 'AXON'
    ..type = 'BLE'
    ..first = now - 3000
    ..last = now - 120
    ..hits = 31
    ..triOk = true
    ..triLat = 35.595123
    ..triLon = -82.551234;
  m.alerts.add(Alert(Det.fromJson({'id': 1, 'ts': now - 2900, 'node': '5D1E00', 'mac': '00:25:DF:11:22:33', 'descr': 'AXON', 'type': 'BLE'}), watch: 'Axon (police body cameras)'));
  m.drones['60:60:1F:00:00:02'] = Drone({'mac': '60:60:1F:00:00:02', 'id': '1581F5FKD22A0016', 'first': now - 1800, 'last': now - 900, 'lat': 35.6012345, 'lon': -82.5601234, 'plat': 35.6000001, 'plon': -82.5599999});
  return m;
}

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();
  setUp(() => SharedPreferences.setMockInitialValues({}));

  group('reports', () {
    test('when the next one is due: every few hours from the last, or the next time of day', () async {
      var now = DateTime(2026, 11, 12, 14, 30).millisecondsSinceEpoch / 1000;
      final r = McpReports()..clock = () => now;
      await r.load();
      expect(r.next, isNull, reason: 'off until set up');
      await r.setUp(ReportEvery.hours, hours: 6);
      expect(r.next, now + 6 * 3600);
      await r.setUp(ReportEvery.daily, dailyAt: 8 * 60);
      expect(DateTime.fromMillisecondsSinceEpoch((r.next! * 1000).round()), DateTime(2026, 11, 13, 8, 0), reason: '08:00 has gone today: tomorrow');
      await r.setUp(ReportEvery.daily, dailyAt: 20 * 60 + 15);
      expect(DateTime.fromMillisecondsSinceEpoch((r.next! * 1000).round()), DateTime(2026, 11, 12, 20, 15));
      // kept across a restart
      final again = McpReports()..clock = () => now;
      await again.load();
      expect((again.every, again.dailyAt), (ReportEvery.daily, 20 * 60 + 15));
    });

    test('due: written on time, waits while MCP is off, the next window starts where the last ended', () async {
      var now = 1800000000.0;
      final model = Echo('Quiet: one Axon body camera, nothing else.');
      final a = granting({'devices'});
      final notes = <String>[];
      final r = McpReports()
        ..clock = (() => now)
        ..provider = (() => model)
        ..access = (() => a)
        ..data = (() => McpData(seen(now), access: a, wardrive: Wardrive(persist: false), probes: Probes(persist: false), board: Board()))
        ..notify = (t, b) => notes.add('$t: $b');
      await r.load();
      await r.setUp(ReportEvery.hours, hours: 2);
      await r.due();
      expect(r.reports, isEmpty, reason: 'not yet');
      now += 2 * 3600 + 1;
      a.on = false;
      await r.due();
      expect(r.reports, isEmpty, reason: 'MCP off: it waits');
      a.on = true;
      await r.due();
      expect(r.reports, hasLength(1));
      expect(r.reports.first.until, now);
      expect(r.reports.first.until - r.reports.first.from, 24 * 3600, reason: 'the first covers the last day');
      expect(notes.single, 'MCP report: Quiet: one Axon body camera, nothing else.');
      // the next one: two hours on, from where this one ended
      final ended = now;
      now += 2 * 3600 + 1;
      await r.due();
      expect(r.reports, hasLength(2));
      expect(r.reports.first.from, ended);
      // a failure is listed, says why, and the window stays for the next try
      model.fail = true;
      now += 2 * 3600 + 1;
      final failed = await r.run();
      expect(failed!.error, isTrue);
      expect(failed.text, contains('down'));
      expect(r.last, r.reports[1].until, reason: 'not moved on by a failure');
      expect(notes, hasLength(2), reason: 'no notification for a failure');
      final again = McpReports();
      await again.load();
      expect(again.reports.map((x) => x.error), [true, false, false]);
    });

    test('what a report is given: the granted data only, positions only with LOCATION', () {
      final now = 1800000000.0;
      final m = seen(now);
      McpData d(Set<String> g) => McpData(m, access: granting(g), wardrive: Wardrive(persist: false), probes: Probes(persist: false), board: Board());
      final devicesOnly = reportInput(d({'devices'}), now - 24 * 3600, now);
      expect(devicesOnly, contains('Axon Body 4'));
      expect(devicesOnly, contains('watch list: Axon (police body cameras)'));
      expect(devicesOnly, isNot(contains('1581F5FKD22A0016')), reason: 'DRONES not granted');
      final drones = reportInput(d({'drones'}), now - 24 * 3600, now);
      expect(drones, contains('1581F5FKD22A0016'));
      expect(drones, isNot(contains('Axon')));
      expect(drones, isNot(contains('35.60')), reason: 'no LOCATION');
      final withLoc = reportInput(d({'drones', 'loc'}), now - 24 * 3600, now);
      expect(withLoc, contains('35.6012345'));
      expect(reportInput(d({}), now - 3600, now), isNot(contains('"devices"')), reason: 'nothing granted: only the window');
      expect(reportPrompt(granting({'devices'})), contains('LOCATION is not granted'));
    });
  });

  group('intel', () {
    test('what the model is given about a device: all the app knows, never where it was', () {
      final now = 1800000000.0;
      final m = seen(now);
      final input = intelInput(McpData(m, access: granting({'devices', 'loc'}), wardrive: Wardrive(persist: false), probes: Probes(persist: false), board: Board()), '00:25:DF:11:22:33');
      expect(input, contains('Axon Body 4'));
      expect(input, contains('"detector_matched": "AXON"'));
      expect(input, contains('watch list: Axon (police body cameras)'));
      expect(input, contains('"randomised_address": false'));
      expect(input, isNot(contains('35.595')), reason: 'even with LOCATION, intel needs no position');
    });

    test('on request it needs DEVICES; its note is kept', () async {
      final now = 1800000000.0;
      final model = Echo('Maker: Axon Enterprise.\nLikely: a body camera.\nWhy it may matter: police.\nConfidence: high.');
      var a = granting({});
      final i = McpIntel()
        ..clock = (() => now)
        ..provider = (() => model)
        ..access = (() => a)
        ..data = (() => McpData(seen(now), access: a, wardrive: Wardrive(persist: false), probes: Probes(persist: false), board: Board()));
      await i.load();
      expect(await i.enrich('00:25:DF:11:22:33'), isNull, reason: 'DEVICES not granted');
      expect(model.given, isEmpty);
      a = granting({'devices'});
      final n = await i.enrich('00:25:df:11:22:33');
      expect(n!.text, startsWith('Maker: Axon Enterprise.'));
      expect(i.notes.keys, ['00:25:DF:11:22:33']);
      expect(model.systems.single, intelPrompt);
      final again = McpIntel();
      await again.load();
      expect(again.notes['00:25:DF:11:22:33']?.text, n.text);
    });

    test('by itself only when switched on, once a device, within its rate', () async {
      var now = 1800000000.0;
      final model = Echo('Maker: unknown.');
      final a = granting({'devices'});
      final m = seen(now);
      final i = McpIntel()
        ..clock = (() => now)
        ..provider = (() => model)
        ..access = (() => a)
        ..data = (() => McpData(m, access: a, wardrive: Wardrive(persist: false), probes: Probes(persist: false), board: Board()));
      await i.load();
      i.watch(m);
      i.autoEnrich('AA:00:00:00:00:01');
      await Future<void>.delayed(const Duration(milliseconds: 20));
      expect(model.given, isEmpty, reason: 'off by default');
      await i.setAuto(true);
      i.autoEnrich('AA:00:00:00:00:01');
      i.autoEnrich('AA:00:00:00:00:01'); // the same one twice: once
      await Future<void>.delayed(const Duration(milliseconds: 20));
      expect(model.given, hasLength(1));
      expect(i.notes.containsKey('AA:00:00:00:00:01'), isTrue);
      i.autoEnrich('AA:00:00:00:00:01');
      await Future<void>.delayed(const Duration(milliseconds: 20));
      expect(model.given, hasLength(1), reason: 'it has a note already');
      // a day's worth spent: no more until it has passed
      for (var k = 0; k < McpIntel.autoPerDay + 5; k++) {
        now += McpIntel.autoGap.inSeconds + 1;
        i.autoEnrich('AA:00:00:00:01:${k.toRadixString(16).padLeft(2, '0').toUpperCase()}');
        await Future<void>.delayed(const Duration(milliseconds: 2));
      }
      await Future<void>.delayed(const Duration(milliseconds: 30));
      expect(model.given.length, McpIntel.autoPerDay);
      expect(i.ready, isTrue);
      a.grants['devices'] = false;
      expect(i.ready, isFalse);
    });
  });
}
