// The MCP relay for AI clients on this computer (data/mcp_relay.dart): it listens on localhost
// only while MCP is on and a board is on USB, wants its token first, passes only JSON-RPC lines
// each way (a console command never reaches the Recon), takes one client at a time, and takes
// its file away when it stops.
import 'dart:async';
import 'dart:convert';
import 'dart:io';

import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/mcp_relay.dart';
import 'package:ouispy_mesh/data/usb_link.dart';

class FakeLink implements LineLink {
  final sent = <String>[];
  final _lines = StreamController<String>.broadcast();
  void feed(String l) => _lines.add(l);
  @override
  String get name => 'fake';
  @override
  bool get open => true;
  @override
  Stream<String> get lines => _lines.stream;
  @override
  Stream<bool> get state => const Stream.empty();
  @override
  Future<bool> start() async => true;
  @override
  Future<void> stop() async {}
  @override
  Future<void> send(String line) async => sent.add(line);
}

Future<void> settle([int ms = 60]) => Future<void>.delayed(Duration(milliseconds: ms));

/// A client of the relay: its lines as they come.
class Client {
  Client._(this.s) {
    s.cast<List<int>>().transform(utf8.decoder).transform(const LineSplitter()).listen(got.add, onDone: () => done = true);
  }
  final Socket s;
  final got = <String>[];
  bool done = false;
  static Future<Client> to(int port) async => Client._(await Socket.connect(InternetAddress.loopbackIPv4, port));
  void line(Object o) => s.write('${o is String ? o : jsonEncode(o)}\n');
}

void main() {
  late Directory tmp;
  setUp(() {
    tmp = Directory.systemTemp.createTempSync('relay');
    McpRelay.fileForTests = '${tmp.path}/relay.json';
  });
  tearDown(() async {
    await McpRelay.I.stop();
    tmp.deleteSync(recursive: true);
  });

  test('only while MCP is on and a board is on USB', () async {
    final link = FakeLink();
    await McpRelay.I.follow(link, serial: '7C:0C:5F:00:00:01', mcpOn: false);
    expect(McpRelay.I.running, isFalse);
    await McpRelay.I.follow(null, mcpOn: true);
    expect(McpRelay.I.running, isFalse);
    await McpRelay.I.follow(link, serial: '7C:0C:5F:00:00:01', mcpOn: true);
    expect(McpRelay.I.running, isTrue);
    final f = jsonDecode(File(McpRelay.file).readAsStringSync()) as Map;
    expect((f['v'], f['port'], f['serial'], f['pid']), (1, McpRelay.I.port, '7C:0C:5F:00:00:01', pid));
    expect('${f['token']}'.length, 32);
    if (!Platform.isWindows) {
      Future<String> mode(String p) async => (await Process.run('stat', Platform.isMacOS ? ['-f', '%Lp', p] : ['-c', '%a', p])).stdout.toString().trim();
      expect(await mode(McpRelay.file), '600', reason: 'the token is this user\'s alone');
      expect(await mode(File(McpRelay.file).parent.path), '700', reason: 'its folder too');
    }
    await McpRelay.I.follow(link, serial: '7C:0C:5F:00:00:01', mcpOn: false);
    expect(McpRelay.I.running, isFalse);
    expect(File(McpRelay.file).existsSync(), isFalse, reason: 'its file goes when it stops');
  });

  test('the token first; then JSON-RPC lines both ways and nothing else', () async {
    final link = FakeLink();
    await McpRelay.I.follow(link, serial: 'S3', mcpOn: true);
    final token = (jsonDecode(File(McpRelay.file).readAsStringSync()) as Map)['token'];

    final bad = await Client.to(McpRelay.I.port!);
    bad.line({'relay': 1, 'token': 'f' * 32});
    await settle();
    expect(bad.got.single, contains('"ok":false'));
    expect(bad.done, isTrue);

    final c = await Client.to(McpRelay.I.port!);
    c.line({'relay': 1, 'token': token});
    await settle();
    expect(jsonDecode(c.got.single), {'relay': 1, 'ok': true, 'serial': 'S3'});
    c.line({'jsonrpc': '2.0', 'id': 'bridge-call-1', 'method': 'tools/call', 'params': {'name': 'recon_status'}});
    c.line('mcp grant control on'); // a console command: never written to the Recon
    c.line('{"jsonrpc":"1.0","id":2}');
    c.line('{not json "jsonrpc"');
    await settle();
    expect(link.sent, hasLength(1));
    expect(jsonDecode(link.sent.single)['id'], 'bridge-call-1');

    link.feed('TLM {"v":1,"kind":"reconblue"}');
    link.feed('{"jsonrpc":"2.0","id":"bridge-call-1","result":{"content":[]}}');
    await settle();
    expect(c.got.skip(1).toList(), ['{"jsonrpc":"2.0","id":"bridge-call-1","result":{"content":[]}}']);
    expect(McpRelay.I.relayed, greaterThanOrEqualTo(1));

    // one client at a time
    final second = await Client.to(McpRelay.I.port!);
    await settle();
    expect(second.got.single, contains('another AI client'));
    c.s.destroy();
  });

  test('isMcpLine: one JSON-RPC 2.0 object on one line', () {
    expect(McpRelay.isMcpLine('{"jsonrpc":"2.0","id":1,"method":"ping"}'), isTrue);
    expect(McpRelay.isMcpLine('mcp danger on'), isFalse);
    expect(McpRelay.isMcpLine('{"jsonrpc":"2.0"}\nmcp on'), isFalse);
    expect(McpRelay.isMcpLine('["jsonrpc"]'), isFalse);
    expect(McpRelay.isMcpLine('{"id":1,"note":"jsonrpc"}'), isFalse);
  });
}
