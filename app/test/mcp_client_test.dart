// The MCP client over the Recon's console (data/mcp.dart): each answer finds its own request
// by id, a request with no answer gives up in time (and tells the Recon), lines that are not MCP
// are left to the console, and the console never sees an MCP line. The Recon's MCP switches
// are read from its `OK mcp ...` line.
import 'dart:convert';

import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/blue_modes.dart';
import 'package:ouispy_mesh/data/local_mesh.dart';
import 'package:ouispy_mesh/data/mcp.dart';
import 'package:ouispy_mesh/data/model.dart';

import 'mcp_fixtures.dart';

/// A client whose lines are kept, and answered only when the test says.
class Wire {
  final sent = <Map<String, dynamic>>[];
  bool up = true;
  late final client = McpClient((l) async {
    if (!up) return false;
    sent.add((jsonDecode(l) as Map).cast<String, dynamic>());
    return true;
  }, timeout: const Duration(milliseconds: 150));

  int idOf(int i) => sent[i]['id'] as int;
  bool answer(int id, Map<String, dynamic> result) => client.feed(jsonEncode({'jsonrpc': '2.0', 'id': id, 'result': result}));
}

Future<void> settle() => Future<void>.delayed(const Duration(milliseconds: 20));

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();

  test('each answer finds its own request by id, whatever order they come in', () async {
    final w = Wire();
    final a = w.client.request('ping');
    final b = w.client.request('tools/list');
    final c = w.client.request('tools/call', {'name': 'identify', 'arguments': <String, dynamic>{}});
    await settle();
    expect(w.sent.map((m) => m['method']), ['ping', 'tools/list', 'tools/call']);
    expect(w.sent.map((m) => m['jsonrpc']).toSet(), {'2.0'});
    final ids = [w.idOf(0), w.idOf(1), w.idOf(2)];
    expect(ids.toSet(), hasLength(3), reason: 'every request its own id');
    expect(w.client.waiting, 3);
    // answered backwards
    expect(w.answer(ids[2], {'content': [], 'isError': false}), isTrue);
    expect(w.answer(ids[0], {}), isTrue);
    expect(w.answer(ids[1], {'tools': []}), isTrue);
    expect(await a, isEmpty);
    expect(await b, {'tools': []});
    expect(await c, {'content': [], 'isError': false});
    expect(w.client.waiting, 0);
  });

  test('an error answer fails its request with the code; -32001 means MCP is off', () async {
    final w = Wire();
    final f = w.client.request('tools/list');
    await settle();
    w.client.feed(jsonEncode({
      'jsonrpc': '2.0',
      'id': w.idOf(0),
      'error': {'code': -32001, 'message': 'MCP is switched off on this Recon (SETTINGS > MCP, or the phone app)'},
    }));
    await expectLater(f, throwsA(isA<McpError>().having((e) => e.code, 'code', -32001).having((e) => e.off, 'off', isTrue)));
  });

  test('no answer: it gives up in time, tells the Recon, and a late answer matches nothing', () async {
    final w = Wire();
    final f = w.client.request('tools/call', {'name': 'recon_status', 'arguments': <String, dynamic>{}});
    await settle();
    final id = w.idOf(0);
    await expectLater(f, throwsA(isA<McpError>().having((e) => e.timedOut, 'timedOut', isTrue)));
    expect(w.client.waiting, 0);
    await settle();
    // notifications/cancelled, with no id of its own
    final cancel = w.sent.last;
    expect(cancel['method'], 'notifications/cancelled');
    expect(cancel.containsKey('id'), isFalse);
    expect((cancel['params'] as Map)['requestId'], id);
    // the answer that comes too late is still taken off the console, and answers nothing
    expect(w.answer(id, {'content': []}), isTrue);
    // and a new request gets a new id
    final g = w.client.request('ping');
    await settle();
    expect(w.sent.last['id'], isNot(id));
    w.answer(w.sent.last['id'] as int, {});
    expect(await g, isEmpty);
  });

  test('lines that are not MCP are left alone; a torn MCP line is taken and dropped', () async {
    final w = Wire();
    final f = w.client.request('ping');
    await settle();
    // the console's own lines, JSON ones too
    expect(w.client.feed('TLM {"v":1,"id":"5D1E00","role":"remote","kind":"reconblue","nodes":[]}'), isFalse);
    expect(w.client.feed('{"mac":"AA:BB:CC:DD:EE:FF","rssi":-61,"type":"BLE","desc":"tracker"}'), isFalse);
    expect(w.client.feed('OK mcp on, irreversible commands blocked'), isFalse);
    expect(w.client.feed('RID {"mac":"60:60:1F:00:00:01","id":"1581F5FKD22A0016"}'), isFalse);
    // a sighting of a network named "jsonrpc" is still a sighting
    expect(w.client.feed('{"mac":"DE:AD:BE:EF:00:01","rssi":-70,"type":"BEACON","info":{"ssid":"jsonrpc"}}'), isFalse);
    expect(isJsonRpcLine('  {"jsonrpc":"2.0","id":1,"result":{}}'), isTrue);
    // MCP, but torn on the way, or for a request no one is waiting on: taken, nothing answered
    expect(w.client.feed('{"jsonrpc":"2.0","id":${w.idOf(0)},"result":{"too'), isTrue);
    expect(w.client.feed('{"jsonrpc":"2.0","id":9999,"result":{}}'), isTrue);
    expect(w.client.feed('{"jsonrpc":"2.0","method":"notifications/tools/list_changed"}'), isTrue);
    expect(w.client.waiting, 1, reason: 'the ping still waits for its own answer');
    w.answer(w.idOf(0), {});
    expect(await f, isEmpty);
  });

  test("a request too long for the Recon's console line fails at once, unsent", () async {
    final w = Wire();
    await expectLater(
      w.client.call('recon_command', {'command': 'faaput ${'X' * 2100}'}),
      throwsA(isA<McpError>().having((e) => e.message, 'message', contains('too long'))),
    );
    expect(w.sent, isEmpty);
    expect(w.client.waiting, 0);
  });

  test('the link down: a request fails at once; a reset fails whatever waits', () async {
    final w = Wire()..up = false;
    await expectLater(w.client.request('ping'), throwsA(isA<McpError>().having((e) => e.code, 'code', McpError.notLinked)));
    expect(w.client.waiting, 0);
    w.up = true;
    final f = w.client.request('ping');
    await settle();
    w.client.reset();
    await expectLater(f, throwsA(isA<McpError>().having((e) => e.code, 'code', McpError.notLinked)));
    expect(w.client.ready, isFalse);
  });

  test('the handshake: initialize, then initialized, then the tools; the instructions are kept', () async {
    final r = ReconSim();
    await r.client.connect(version: '0.2.189');
    expect(r.requests.map((m) => m['method']), ['initialize', 'notifications/initialized', 'tools/list']);
    final init = r.requests.first['params'] as Map;
    expect(init['protocolVersion'], '2025-06-18');
    expect((init['clientInfo'] as Map)['name'], 'oui-spy-app');
    expect((init['clientInfo'] as Map)['version'], '0.2.189');
    expect(init['capabilities'], isEmpty);
    expect(r.requests[1].containsKey('id'), isFalse, reason: 'a notification');
    expect(r.client.ready, isTrue);
    expect(r.client.tools.map((t) => t.name), ['recon_status', 'recon_command', 'wardrive', 'open_app', 'grove_sensors', 'set_theme', 'identify']);
    expect(r.client.tools[1].inputSchema['required'], ['command']);
    expect(r.client.instructions, startsWith('OUI SPY Recon'));
    expect(r.client.server!['name'], 'oui-spy-recon');
  });

  test('tools/call: its text, and whether the Recon called it an error', () async {
    final r = ReconSim()..results['recon_command'] = (a) => a['command'] == 'wipe' ? 'refused: irreversible commands are blocked over MCP' : 'OK ${a['command']}';
    await r.client.connect();
    final ok = await r.client.call('recon_command', {'command': 'wd on'});
    expect(ok.text, 'OK wd on');
    expect(ok.isError, isFalse);
    final no = await r.client.call('recon_command', {'command': 'wipe'});
    expect(no.isError, isTrue);
    expect(no.text, startsWith('refused:'));
    expect(r.calls.last.$1, 'recon_command');
    expect(r.calls.last.$2, {'command': 'wipe'});
    await expectLater(r.client.call('format_card', {}), throwsA(isA<McpError>().having((e) => e.code, 'code', -32602)));
  });

  test('MCP off on the Recon: the handshake fails as off', () async {
    final r = ReconSim(on: false);
    await expectLater(r.client.connect(), throwsA(isA<McpError>().having((e) => e.off, 'off', isTrue)));
    expect(r.client.ready, isFalse);
  });

  test("the console never sees MCP: answers go to the board's MCP client, its requests are quiet", () async {
    final m = Model();
    final link = FakeLink();
    final mesh = LocalMesh(m, link);
    await mesh.start();
    final seen = <String>[];
    final sub = mesh.console.stream.listen((c) => seen.add(c.line));
    final f = mesh.mcp.request('ping');
    await settle();
    final req = (jsonDecode(link.sent.last) as Map).cast<String, dynamic>();
    expect(req['method'], 'ping');
    // a long answer, as the Recon sends them
    link.feed(jsonEncode({
      'jsonrpc': '2.0',
      'id': req['id'],
      'result': {'pad': 'x' * 20000},
    }));
    link.feed('OK mcp on, irreversible commands blocked');
    await settle();
    expect((await f)['pad'], hasLength(20000));
    expect(seen, ['OK mcp on, irreversible commands blocked'], reason: 'only the console line; no request or answer');
    expect(mesh.console.ring.where((l) => l.line.contains('jsonrpc')), isEmpty);
    // the link dropping fails what waits
    final g = mesh.mcp.request('ping');
    await settle();
    link.drop();
    await expectLater(g, throwsA(isA<McpError>()));
    await sub.cancel();
    await mesh.stop();
  });

  test("the Recon's MCP switches come from its OK mcp line, whoever changed them", () {
    final c = ReconCtl();
    expect(c.mcpOn, isNull);
    c.parse('OK mcp on, irreversible commands blocked', 1);
    expect((c.mcpOn, c.mcpDanger), (true, false));
    c.parse('OK mcp off, irreversible commands allowed', 2);
    expect((c.mcpOn, c.mcpDanger), (false, true));
    c.parse('ERR usage: mcp [on | off | danger on | danger off]', 3);
    expect((c.mcpOn, c.mcpDanger), (false, true), reason: 'an error changes nothing');
    expect(c.lastReply, isEmpty, reason: 'not a mode verb: nothing under the mode controls');
    c.clear();
    expect(c.mcpOn, isNull);

    final b = Board(clock: () => 1000);
    b.feed('OK mcp on, irreversible commands allowed');
    expect((b.ctl.mcpOn, b.ctl.mcpDanger), (true, true));
    // the person's verbs, as the Recon reads them
    expect(ReconCmd.mcp, 'mcp');
    expect([ReconCmd.mcpSet(true), ReconCmd.mcpSet(false)], ['mcp on', 'mcp off']);
    expect([ReconCmd.mcpDanger(true), ReconCmd.mcpDanger(false)], ['mcp danger on', 'mcp danger off']);
  });
}
