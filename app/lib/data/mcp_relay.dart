// The Recon's MCP for AI clients on this computer while the app holds its USB port. With Board on
// USB on, the app has the Recon's S3 port to itself, so the oui-spy-recon MCP bridge
// (firmware/oui-spy-recon-blue/tools/ouispy_mcp_bridge.py, which Claude Code, Claude Desktop,
// Codex and other clients launch) cannot open it. While MCP is on, the app relays for it instead:
//
//   - it listens on 127.0.0.1 only, on a port the system picks, and writes
//     ~/.cache/ouispy/relay.json {"v":1,"port":...,"token":...,"serial":...,"pid":...} (readable by
//     this user alone), which the bridge reads;
//   - a client's first line is {"relay":1,"token":"..."}; the app answers {"relay":1,"ok":true}, or
//     ok false and closes. One client at a time;
//   - after that only MCP lines pass: a line that is a JSON-RPC 2.0 object goes to the Recon's
//     console, and the console's JSON-RPC lines come back. Nothing else is written to the Recon, so
//     a client can never type a console command (`mcp grant ...` and the like): what it may do is
//     what the Recon's own grants allow (SETTINGS > MCP, or the app's Settings > MCP);
//   - it stops, and removes the file, when the port is let go, MCP is switched off or the app quits.
import 'dart:async';
import 'dart:convert';
import 'dart:io';
import 'dart:math';

import 'usb_link.dart';

class McpRelay {
  McpRelay._();
  static final I = McpRelay._();

  ServerSocket? _srv;
  Socket? _client;
  StreamSubscription<String>? _fromRecon;
  LineLink? _link;
  String _token = '', _serial = '';

  /// Relaying now (Settings > MCP shows it).
  bool get running => _srv != null;
  int? get port => _srv?.port;

  /// Calls relayed since it started.
  int relayed = 0;

  /// A test's own file instead of the user's.
  static String? fileForTests;

  /// Where the bridge looks for it (the same path on every system).
  static String get file {
    if (fileForTests != null) return fileForTests!;
    final home = Platform.environment['HOME'] ?? Platform.environment['USERPROFILE'] ?? '.';
    return '$home${Platform.pathSeparator}.cache${Platform.pathSeparator}ouispy${Platform.pathSeparator}relay.json';
  }

  /// Relays for [link] (the Recon's S3 on USB, [serial] its USB serial number); stops if [link]
  /// is null. Only on a computer: a phone has no desktop AI clients to serve.
  Future<void> follow(LineLink? link, {String serial = '', required bool mcpOn}) async {
    final desk = Platform.isMacOS || Platform.isLinux || Platform.isWindows;
    if (!desk || link == null || !mcpOn) {
      await stop();
      return;
    }
    if (identical(link, _link) && _srv != null) return;
    await stop();
    _link = link;
    _serial = serial;
    final r = Random.secure();
    _token = List.generate(16, (_) => r.nextInt(256).toRadixString(16).padLeft(2, '0')).join();
    try {
      _srv = await ServerSocket.bind(InternetAddress.loopbackIPv4, 0);
    } catch (_) {
      _srv = null;
      return;
    }
    _srv!.listen(_accept);
    _fromRecon = link.lines.listen(_toClient);
    await _writeFile();
  }

  Future<void> _writeFile() async {
    final f = File(file);
    try {
      await f.parent.create(recursive: true);
      final tmp = File('${f.path}.tmp');
      // this user's alone before the token goes in (its folder too): made with the umask's mode
      // (0644 on most systems), the file was anyone's to read until the chmod after the write
      await tmp.writeAsString('');
      if (!Platform.isWindows) {
        await Process.run('chmod', ['700', f.parent.path]);
        final r = await Process.run('chmod', ['600', tmp.path]);
        if (r.exitCode != 0) throw FileSystemException('chmod', tmp.path);
      }
      await tmp.writeAsString(jsonEncode({'v': 1, 'port': _srv!.port, 'token': _token, 'serial': _serial, 'pid': pid}));
      await tmp.rename(f.path);
    } catch (_) {
      // no file: the bridge goes to the port itself and says it is busy
    }
  }

  void _accept(Socket s) {
    if (_client != null) {
      s.write('${jsonEncode({'relay': 1, 'ok': false, 'why': 'another AI client is connected'})}\n');
      s.destroy();
      return;
    }
    var hello = true;
    _client = s;
    s
        .cast<List<int>>()
        .transform(utf8.decoder)
        .transform(const LineSplitter())
        .listen(
          (line) {
            if (hello) {
              hello = false;
              if (!_helloOk(line)) {
                s.write('${jsonEncode({'relay': 1, 'ok': false})}\n');
                _drop(s);
                return;
              }
              s.write('${jsonEncode({'relay': 1, 'ok': true, 'serial': _serial})}\n');
              return;
            }
            final l = line.trim();
            if (isMcpLine(l) && (_link?.open ?? false)) {
              relayed++;
              unawaited(_link!.send(l));
            }
          },
          onDone: () => _drop(s),
          onError: (_) => _drop(s),
          cancelOnError: true,
        );
  }

  bool _helloOk(String line) {
    try {
      final j = jsonDecode(line);
      if (j is! Map || j['relay'] != 1) return false;
      final t = '${j['token']}';
      if (t.length != _token.length) return false;
      var d = 0; // the same time for every wrong token
      for (var i = 0; i < t.length; i++) {
        d |= t.codeUnitAt(i) ^ _token.codeUnitAt(i);
      }
      return d == 0;
    } catch (_) {
      return false;
    }
  }

  /// One MCP message: a JSON-RPC 2.0 object on one line. Anything else never reaches the Recon.
  static bool isMcpLine(String l) {
    if (!l.startsWith('{') || !l.contains('"jsonrpc"') || l.contains('\n') || l.contains('\r')) return false;
    try {
      final j = jsonDecode(l);
      return j is Map && j['jsonrpc'] == '2.0';
    } catch (_) {
      return false;
    }
  }

  void _toClient(String line) {
    final c = _client;
    if (c == null) return;
    final l = line.trim();
    if (l.startsWith('{') && l.contains('"jsonrpc"')) {
      try {
        c.write('$l\n');
      } catch (_) {
        _drop(c);
      }
    }
  }

  void _drop(Socket s) {
    if (identical(_client, s)) _client = null;
    s.destroy();
  }

  Future<void> stop() async {
    final c = _client;
    _client = null;
    c?.destroy();
    await _fromRecon?.cancel();
    _fromRecon = null;
    await _srv?.close();
    final had = _srv != null;
    _srv = null;
    _link = null;
    if (had) {
      try {
        final f = File(file);
        if (f.existsSync() && (jsonDecode(f.readAsStringSync()) as Map)['token'] == _token) f.deleteSync();
      } catch (_) {}
    }
  }
}
