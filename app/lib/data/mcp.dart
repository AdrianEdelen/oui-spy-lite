// MCP (Model Context Protocol, revision 2025-06-18) over a board's console. A Recon answers MCP
// on the console the app already reads (firmware rb_mcp.cpp, MCP.md): a line that starts with
// `{` and carries "jsonrpc" is one JSON-RPC 2.0 message, and the Recon answers each request
// with one line on the link it came in on. The client sends its lines quietly (never echoed
// into the console), matches each answer to its request by id, and gives up on a request left
// unanswered for [McpClient.timeout], telling the Recon so (notifications/cancelled), as the
// spec asks.
//
//   -> {"jsonrpc":"2.0","id":7,"method":"tools/call","params":{"name":"wardrive","arguments":{"action":"on"}}}
//   <- {"jsonrpc":"2.0","id":7,"result":{"content":[{"type":"text","text":"OK wd on ..."}],"isError":false}}
import 'dart:async';
import 'dart:convert';

/// The MCP revision the app speaks first.
const mcpProtocol = '2025-06-18';

/// Revisions the app can work with (the Recon answers with one of these).
const mcpProtocols = {'2025-06-18', '2025-03-26', '2024-11-05'};

/// A console line that may be an MCP message (the Recon's start {"jsonrpc":"2.0", ...): the MCP
/// client looks at it first, and keeps it when it is one.
bool isJsonRpcLine(String line) {
  final l = line.trimLeft();
  return l.startsWith('{') && l.contains('"jsonrpc"');
}

/// The longest line the Recon's console takes (rb_mesh.cpp reads 2200 bytes a line): a longer
/// request would arrive cut short and never be answered.
const mcpMaxLine = 2048;

/// A JSON-RPC error from the Recon, or the request's own failure (no link, no answer).
class McpError implements Exception {
  const McpError(this.code, this.message);
  final int code;
  final String message;

  /// The request never reached the Recon (no link), or no answer came back in time.
  static const notLinked = -32099, noAnswer = -32098;

  /// The Recon has MCP switched off: it answers every request with -32001.
  bool get off => code == -32001;
  bool get timedOut => code == noAnswer;

  @override
  String toString() => message;
}

/// One of the Recon's tools, as tools/list describes it.
class McpTool {
  const McpTool(this.name, {this.title = '', this.description = '', this.inputSchema = const {'type': 'object'}});

  factory McpTool.fromJson(Map<String, dynamic> j) => McpTool(
    '${j['name'] ?? ''}',
    title: '${j['title'] ?? ''}',
    description: '${j['description'] ?? ''}',
    inputSchema: j['inputSchema'] is Map ? (j['inputSchema'] as Map).cast<String, dynamic>() : const {'type': 'object'},
  );

  final String name, title, description;

  /// A JSON Schema object for the tool's arguments.
  final Map<String, dynamic> inputSchema;
}

/// What a tool call gave back: its text, and whether the Recon called it an error.
class McpResult {
  const McpResult(this.text, {this.isError = false});
  final String text;
  final bool isError;
}

class McpClient {
  McpClient(this._send, {this.timeout = const Duration(seconds: 20)});

  /// Sends one line to the board; false when the link is down.
  final Future<bool> Function(String line) _send;

  /// How long a request may wait for its answer.
  final Duration timeout;

  // ids keep counting for the client's whole life: an answer that comes after its request gave
  // up never matches a newer one
  int _next = 1;
  final _waiting = <int, Completer<Map<String, dynamic>>>{};
  Future<void> _sending = Future.value();

  /// From the handshake: what the Recon said about itself (serverInfo, protocolVersion and
  /// its instructions); null until [connect] has run on this link.
  Map<String, dynamic>? server;

  /// The Recon's tools, from tools/list.
  List<McpTool> tools = const [];

  /// The handshake is done on this link and the tools are known.
  bool get ready => server != null;

  /// How the Recon says it should be used (its instructions); '' before the handshake.
  String get instructions => '${server?['instructions'] ?? ''}';

  /// Requests still waiting for their answer.
  int get waiting => _waiting.length;

  /// A console line: true when it is an MCP message, which is then the client's alone (an
  /// answer to one of its requests, or to nothing it is still waiting for). JSON that only
  /// mentions "jsonrpc" (a sighting of a network named so) stays the console's.
  bool feed(String line) {
    if (!isJsonRpcLine(line)) return false;
    final Object? j;
    try {
      j = jsonDecode(line.trim());
    } catch (_) {
      return true; // torn on the way: its request runs out of time
    }
    if (j is! Map || j['jsonrpc'] != '2.0') return false;
    final id = j['id'];
    final key = id is num ? id.toInt() : int.tryParse('${id ?? ''}');
    final waiter = key == null ? null : _waiting.remove(key);
    if (waiter == null) return true; // not ours, or given up on
    final e = j['error'];
    if (e is Map) {
      waiter.completeError(McpError(e['code'] is num ? (e['code'] as num).toInt() : -32603, '${e['message'] ?? 'error'}'));
    } else {
      final r = j['result'];
      waiter.complete(r is Map ? r.cast<String, dynamic>() : <String, dynamic>{});
    }
    return true;
  }

  /// One request and its answer's result; an [McpError] for an error answer, a link that is
  /// down, or no answer within [wait] (default [timeout]).
  Future<Map<String, dynamic>> request(String method, [Map<String, dynamic>? params, Duration? wait]) async {
    final id = _next++;
    final msg = {'jsonrpc': '2.0', 'id': id, 'method': method, 'params': ?params};
    if (utf8.encode(jsonEncode(msg)).length > mcpMaxLine) {
      throw const McpError(-32600, "the request is too long for the Recon's console (2 KB a line)");
    }
    final answer = Completer<Map<String, dynamic>>();
    _waiting[id] = answer;
    final limit = wait ?? timeout;
    // listened to from the start: an answer (or a reset) can come before the send returns
    final reply = answer.future.timeout(limit);
    if (!await _line(msg)) {
      _waiting.remove(id);
      reply.ignore();
      throw const McpError(McpError.notLinked, 'the Recon is not linked');
    }
    try {
      return await reply;
    } on TimeoutException {
      _waiting.remove(id);
      unawaited(notify('notifications/cancelled', {'requestId': id, 'reason': 'no answer in time'}));
      throw McpError(McpError.noAnswer, 'no answer from the Recon in ${limit.inSeconds} s');
    }
  }

  /// A notification: nothing comes back.
  Future<void> notify(String method, [Map<String, dynamic>? params]) async {
    await _line({'jsonrpc': '2.0', 'method': method, 'params': ?params});
  }

  /// One line at a time: two of the client's own lines never interleave on the link.
  Future<bool> _line(Map<String, dynamic> msg) {
    final line = jsonEncode(msg);
    final sent = _sending.then((_) => _send(line)).catchError((Object _) => false);
    _sending = sent;
    return sent;
  }

  /// The handshake (initialize, then notifications/initialized) and the tool list. Again
  /// after [reset]: a link that dropped, or another Recon.
  Future<void> connect({String version = ''}) async {
    final r = await request('initialize', {
      'protocolVersion': mcpProtocol,
      'capabilities': <String, dynamic>{},
      // the Recon's MCP screen says who connected by this name
      'clientInfo': {'name': 'oui-spy-app', 'title': 'OUI SPY app', 'version': version},
    });
    final v = '${r['protocolVersion'] ?? ''}';
    if (!mcpProtocols.contains(v)) throw McpError(-32602, 'the Recon speaks MCP $v, which this app does not');
    await notify('notifications/initialized');
    final list = await listTools();
    final info = r['serverInfo'];
    server = {if (info is Map) ...info.cast<String, dynamic>(), 'protocolVersion': v, 'instructions': '${r['instructions'] ?? ''}'};
    tools = list;
  }

  /// Every tool, page after page (the Recon sends them all at once).
  Future<List<McpTool>> listTools() async {
    final out = <McpTool>[];
    String? cursor;
    for (var page = 0; page < 20; page++) {
      final r = await request('tools/list', cursor == null ? null : {'cursor': cursor});
      for (final t in (r['tools'] as List? ?? const [])) {
        if (t is Map) out.add(McpTool.fromJson(t.cast<String, dynamic>()));
      }
      final next = r['nextCursor'];
      cursor = next is String && next.isNotEmpty ? next : null;
      if (cursor == null) break;
    }
    return [for (final t in out) if (t.name.isNotEmpty) t];
  }

  /// Runs one tool; its text (every text block, joined), and whether it failed. A failure
  /// to run it at all (an unknown tool, MCP switched off, no answer) is an [McpError].
  Future<McpResult> call(String name, Map<String, dynamic> args, {Duration? wait}) async {
    final r = await request('tools/call', {'name': name, 'arguments': args}, wait);
    final parts = [
      for (final c in (r['content'] as List? ?? const []))
        if (c is Map && c['type'] == 'text') '${c['text'] ?? ''}' else if (c is Map) '[${c['type']} content]',
    ];
    var text = parts.join('\n');
    if (text.isEmpty && r['structuredContent'] != null) text = jsonEncode(r['structuredContent']);
    return McpResult(text, isError: r['isError'] == true);
  }

  Future<void> ping() => request('ping');

  /// The link dropped (or went to another board): whatever waits fails now, and the next use
  /// starts with a fresh handshake.
  void reset([String why = 'the link to the Recon dropped']) {
    server = null;
    tools = const [];
    final w = _waiting.values.toList();
    _waiting.clear();
    for (final c in w) {
      if (!c.isCompleted) c.completeError(McpError(McpError.notLinked, why));
    }
  }
}
