// The model providers the MCP tab can ask: Ollama on your own network, or Anthropic (Claude),
// OpenAI or Google (Gemini) in the cloud. Each turns the conversation and the Recon's MCP tools
// into its own API's request, and reads back text and tool calls. Checked against each
// provider's API reference (November 2026):
//
//   Ollama     POST {server}/api/chat, stream false. tools [{type: function, function: {name,
//              description, parameters}}]; the answer's message.tool_calls[].function {name,
//              arguments (an object)}; results go back as {role: tool, content, tool_name}.
//              Models: GET {server}/api/tags.
//   Anthropic  POST https://api.anthropic.com/v1/messages (x-api-key, anthropic-version).
//              tools [{name, description, input_schema}]; tool_use blocks {id, name, input},
//              stop_reason tool_use; results as tool_result blocks {tool_use_id, content,
//              is_error} first in the next user message. The assistant's content goes back
//              unchanged (its thinking blocks must).
//   OpenAI     POST https://api.openai.com/v1/chat/completions (Bearer key). tools [{type:
//              function, function: {name, description, parameters}}]; message.tool_calls[] {id,
//              function: {name, arguments (a JSON string)}}; results as {role: tool,
//              tool_call_id, content}. Models: GET /v1/models.
//   Gemini     POST https://generativelanguage.googleapis.com/v1beta/models/{model}:generateContent
//              (x-goog-api-key). tools [{functionDeclarations: [{name, description, parameters
//              (an OpenAPI subset)}]}]; functionCall parts {id, name, args}; results as
//              functionResponse parts {id, name, response} in a user turn. The model's parts go
//              back unchanged (their thought signatures must). Models: GET /v1beta/models.
import 'dart:async';
import 'dart:convert';

import 'package:http/http.dart' as http;

import 'mcp.dart';
import 'mcp_settings.dart';

int _callSeq = 0;

/// A tool call the model asked for.
class ToolCall {
  ToolCall(this.name, this.args, {String? id, this.wire = '', this.kind, this.bad = ''}) : id = id ?? 'call_${++_callSeq}';

  /// Always set: the provider's own id, or one made up here when it gives none.
  final String id;
  final String name;
  final Map<String, dynamic> args;

  /// The provider's own id for it ('' when it gave none).
  final String wire;

  /// The provider that asked for it.
  final LlmKind? kind;

  /// Arguments that were not a JSON object, as they came: the call is not run, and the model
  /// is told why.
  final String bad;
}

/// What running one call gave back.
class ToolOutcome {
  ToolOutcome(this.call, this.text, {this.isError = false});
  final ToolCall call;
  final String text;
  final bool isError;
}

/// One turn of the conversation, in the app's own terms: each provider maps it to its API.
sealed class Turn {}

class UserTurn extends Turn {
  UserTurn(this.text);
  final String text;
}

class ModelTurn extends Turn {
  ModelTurn(this.text, this.calls, {this.kind, this.raw});
  final String text;
  final List<ToolCall> calls;

  /// Who answered, and its own message: sent back as it came when the same provider is asked
  /// again (Claude's thinking blocks and Gemini's thought signatures must go back unchanged).
  final LlmKind? kind;
  final Object? raw;
}

/// The results of the previous model turn's calls, one for each.
class ToolTurn extends Turn {
  ToolTurn(this.results);
  final List<ToolOutcome> results;
}

/// One answer from the model.
class LlmReply {
  LlmReply(this.text, this.calls, {this.raw, this.stop = '', this.kind});
  final String text;
  final List<ToolCall> calls;
  final Object? raw;

  /// Why it stopped, in the provider's words (end_turn, tool_calls, STOP ...).
  final String stop;
  final LlmKind? kind;
  bool get empty => text.trim().isEmpty && calls.isEmpty;
  ModelTurn get turn => ModelTurn(text, calls, kind: kind, raw: raw);
}

class LlmError implements Exception {
  LlmError(this.message, {this.status});
  final String message;
  final int? status;
  @override
  String toString() => message;
}

/// A tool's input schema as an object schema (every provider wants one at the top).
Map<String, dynamic> objectSchema(Map<String, dynamic> s) => {
  ...s,
  'type': 'object',
  if (s['properties'] is! Map) 'properties': <String, dynamic>{},
};

/// Tool arguments as they came: an object (Ollama, Anthropic, Gemini) or a JSON string
/// (OpenAI). Anything that is not an object is kept as text in the second field.
(Map<String, dynamic>, String) argsOf(Object? a) {
  if (a == null) return (<String, dynamic>{}, '');
  if (a is Map) return (a.cast<String, dynamic>(), '');
  if (a is String) {
    if (a.trim().isEmpty) return (<String, dynamic>{}, '');
    try {
      final j = jsonDecode(a);
      if (j is Map) return (j.cast<String, dynamic>(), '');
    } catch (_) {}
    return (<String, dynamic>{}, a);
  }
  return (<String, dynamic>{}, '$a');
}

/// A call id another provider takes: letters, digits, _ and - only, and no longer than [max]
/// when there is a limit (OpenAI's is 40). The same id always comes out the same.
String safeId(String id, {int max = 0}) {
  var s = id.replaceAll(RegExp(r'[^A-Za-z0-9_-]'), '_');
  if (s.isEmpty) s = 'call';
  if (max > 0 && s.length > max) {
    var h = 0x811C9DC5; // FNV-1a
    for (final c in s.codeUnits) {
      h = ((h ^ c) * 0x01000193) & 0xFFFFFFFF;
    }
    s = 'call_${h.toRadixString(16)}';
  }
  return s;
}

/// Consecutive messages from the same side as one (a tool turn and the next question are
/// both the user's), their [field] lists joined in order.
List<Map<String, dynamic>> mergeRoles(List<Map<String, dynamic>> msgs, String field) {
  final out = <Map<String, dynamic>>[];
  for (final m in msgs) {
    if (out.isNotEmpty && out.last['role'] == m['role'] && out.last[field] is List && m[field] is List) {
      final last = out.removeLast();
      out.add({...last, field: [...last[field] as List, ...m[field] as List]});
    } else {
      out.add(m);
    }
  }
  return out;
}

abstract class LlmProvider {
  LlmProvider(this.model, {http.Client? client}) : _http = client ?? _shared;
  static final _shared = http.Client();
  final String model;
  final http.Client _http;

  LlmKind get kind;

  /// The provider and model, as the app shows them.
  String get label => model.isEmpty ? kind.label : '${kind.label} · $model';

  /// The key, kept out of any error text.
  String get secret => '';

  /// One round: the conversation so far, with the tools on offer.
  Future<LlmReply> send(String system, List<Turn> history, List<McpTool> tools);

  /// The models to pick from.
  Future<List<String>> models();

  /// That the server or the key works, spending no tokens: what it found, in words.
  Future<String> check();

  Future<Map<String, dynamic>> fetch(Uri u, {Map<String, String> headers = const {}, Object? body, Duration timeout = const Duration(seconds: 120)}) async {
    final http.Response r;
    try {
      final h = {...headers, if (body != null) 'content-type': 'application/json'};
      r = await (body == null ? _http.get(u, headers: h) : _http.post(u, headers: h, body: jsonEncode(body))).timeout(timeout);
    } on TimeoutException {
      throw LlmError('${kind.label} did not answer in ${timeout.inSeconds} s');
    } catch (e) {
      final s = '$e';
      throw LlmError(_scrub("Can't reach ${kind.label}: ${s.length > 160 ? '${s.substring(0, 160)}...' : s}"));
    }
    Object? j;
    try {
      j = jsonDecode(utf8.decode(r.bodyBytes));
    } catch (_) {}
    if (r.statusCode < 200 || r.statusCode >= 300) {
      throw LlmError(_scrub('${kind.label} answered ${r.statusCode}: ${_errorText(j) ?? r.reasonPhrase ?? 'an error'}'), status: r.statusCode);
    }
    if (j is! Map) throw LlmError('${kind.label} answered with something that is not JSON');
    return j.cast<String, dynamic>();
  }

  // Ollama: {"error": "..."}; Anthropic, OpenAI and Gemini: {"error": {"message": ...}}
  static String? _errorText(Object? j) {
    if (j is! Map) return null;
    final e = j['error'];
    if (e is String) return e;
    if (e is Map) return '${e['message'] ?? e['type'] ?? e['status'] ?? 'an error'}';
    return null;
  }

  String _scrub(String s) => secret.length >= 6 ? s.replaceAll(secret, '[key]') : s;
}

// ------------------------------------------------------------------ Ollama

class OllamaProvider extends LlmProvider {
  OllamaProvider(this.base, super.model, {super.client});

  /// The server, as http://host:11434.
  final String base;

  @override
  LlmKind get kind => LlmKind.ollama;

  Map<String, dynamic> request(String system, List<Turn> history, List<McpTool> tools) => {
    'model': model,
    'stream': false,
    'messages': [
      {'role': 'system', 'content': system},
      for (final t in history) ..._messages(t),
    ],
    if (tools.isNotEmpty)
      'tools': [
        for (final t in tools)
          {
            'type': 'function',
            'function': {'name': t.name, 'description': t.description, 'parameters': objectSchema(t.inputSchema)},
          },
      ],
    // room for the tools, the system prompt and the Recon's long status: past Ollama's default
    // context the start of the conversation (the system prompt and the tools) silently drops
    'options': {'num_ctx': 16384},
  };

  static List<Map<String, dynamic>> _messages(Turn t) => switch (t) {
    UserTurn(:final text) => [
      {'role': 'user', 'content': text},
    ],
    ModelTurn(:final text, :final calls) => [
      {
        'role': 'assistant',
        'content': text,
        if (calls.isNotEmpty)
          'tool_calls': [
            for (final c in calls)
              {
                'function': {'name': c.name, 'arguments': c.args},
              },
          ],
      },
    ],
    ToolTurn(:final results) => [
      for (final r in results) {'role': 'tool', 'content': r.text.isEmpty ? '(no output)' : r.text, 'tool_name': r.call.name},
    ],
  };

  LlmReply parse(Map<String, dynamic> j) {
    final m = j['message'] is Map ? (j['message'] as Map).cast<String, dynamic>() : const <String, dynamic>{};
    final calls = <ToolCall>[];
    for (final c in (m['tool_calls'] as List? ?? const [])) {
      final f = c is Map ? c['function'] : null;
      if (f is! Map) continue;
      final (args, bad) = argsOf(f['arguments']);
      calls.add(ToolCall('${f['name'] ?? ''}', args, kind: kind, bad: bad));
    }
    return LlmReply('${m['content'] ?? ''}'.trim(), calls, stop: '${j['done_reason'] ?? ''}', kind: kind);
  }

  @override
  Future<LlmReply> send(String system, List<Turn> history, List<McpTool> tools) async =>
      // a model loading into memory for the first question takes a while
      parse(await fetch(Uri.parse('$base/api/chat'), body: request(system, history, tools), timeout: const Duration(seconds: 240)));

  @override
  Future<List<String>> models() async {
    final j = await fetch(Uri.parse('$base/api/tags'), timeout: const Duration(seconds: 10));
    return [
      for (final m in (j['models'] as List? ?? const []))
        if (m is Map && '${m['name'] ?? ''}'.isNotEmpty) '${m['name']}',
    ]..sort();
  }

  @override
  Future<String> check() async {
    final n = (await models()).length;
    return n == 0 ? 'Ollama answers but has no models yet: pull one on the server (ollama pull qwen3)' : 'Ollama answers: $n model${n == 1 ? '' : 's'}';
  }
}

// ------------------------------------------------------------------ Anthropic

class AnthropicProvider extends LlmProvider {
  AnthropicProvider(this.key, super.model, {super.client});
  final String key;
  static const api = 'https://api.anthropic.com/v1';

  /// The API version (the latest, per Anthropic's versioning page).
  static const version = '2026-10-21';

  /// The models offered in Settings > MCP, the first the default.
  static const offered = ['claude-sonnet-5-5', 'claude-opus-5-5', 'claude-haiku-5-5', 'claude-fable-5-1'];

  @override
  LlmKind get kind => LlmKind.anthropic;
  @override
  String get secret => key;
  Map<String, String> get _headers => {'x-api-key': key, 'anthropic-version': version};

  Map<String, dynamic> request(String system, List<Turn> history, List<McpTool> tools) => {
    'model': model,
    // thinking (on by default on these models) counts toward it too
    'max_tokens': 16000,
    'system': system,
    if (tools.isNotEmpty)
      'tools': [
        for (final t in tools) {'name': t.name, 'description': t.description, 'input_schema': objectSchema(t.inputSchema)},
      ],
    'messages': mergeRoles([for (final t in history) _message(t)], 'content'),
  };

  static Map<String, dynamic> _message(Turn t) => switch (t) {
    UserTurn(:final text) => {
      'role': 'user',
      'content': [
        {'type': 'text', 'text': text},
      ],
    },
    // its own answer goes back exactly as it came (thinking blocks and all)
    ModelTurn(:final kind, :final raw) when kind == LlmKind.anthropic && raw is List => {'role': 'assistant', 'content': raw},
    ModelTurn(:final text, :final calls) => {
      'role': 'assistant',
      'content': [
        if (text.isNotEmpty) {'type': 'text', 'text': text},
        for (final c in calls) {'type': 'tool_use', 'id': safeId(c.id), 'name': c.name, 'input': c.args},
      ],
    },
    ToolTurn(:final results) => {
      'role': 'user',
      'content': [
        for (final r in results)
          {'type': 'tool_result', 'tool_use_id': safeId(r.call.id), 'content': r.text.isEmpty ? '(no output)' : r.text, if (r.isError) 'is_error': true},
      ],
    },
  };

  LlmReply parse(Map<String, dynamic> j) {
    final content = j['content'] is List ? j['content'] as List : const [];
    final text = <String>[];
    final calls = <ToolCall>[];
    for (final b in content) {
      if (b is! Map) continue;
      if (b['type'] == 'text') text.add('${b['text'] ?? ''}');
      if (b['type'] == 'tool_use') {
        final id = '${b['id'] ?? ''}';
        final (args, bad) = argsOf(b['input']);
        calls.add(ToolCall('${b['name'] ?? ''}', args, id: id.isEmpty ? null : id, wire: id, kind: kind, bad: bad));
      }
    }
    return LlmReply(text.join('\n').trim(), calls, raw: content, stop: '${j['stop_reason'] ?? ''}', kind: kind);
  }

  @override
  Future<LlmReply> send(String system, List<Turn> history, List<McpTool> tools) async =>
      parse(await fetch(Uri.parse('$api/messages'), headers: _headers, body: request(system, history, tools)));

  @override
  Future<List<String>> models() async => offered;

  @override
  Future<String> check() async {
    await fetch(Uri.parse('$api/models?limit=1'), headers: _headers, timeout: const Duration(seconds: 20));
    return 'The key works';
  }
}

// ------------------------------------------------------------------ OpenAI

class OpenAiProvider extends LlmProvider {
  OpenAiProvider(this.key, super.model, {super.client});
  final String key;
  static const api = 'https://api.openai.com/v1';

  // models that turned reasoning_effort "none" away: not sent to them again this session
  static final _noEffort = <String>{};

  @override
  LlmKind get kind => LlmKind.openai;
  @override
  String get secret => key;
  Map<String, String> get _headers => {'authorization': 'Bearer $key'};

  /// The GPT-5 generation on takes reasoning_effort, and OpenAI documents Chat Completions
  /// function calling with reasoning off ("none"; GPT-6 Luna needs it). GPT-6 Astra and GPT-6.1
  /// Sol take neither "none" nor tools here.
  bool get effortNone {
    final m = model.toLowerCase();
    return RegExp(r'^gpt-[5-9]').hasMatch(m) && !m.contains('astra') && !m.contains('-sol') && !_noEffort.contains(model);
  }

  /// o-series and the GPT-5 generation on take developer messages in place of system ones.
  bool get _developer => RegExp(r'^(o\d|gpt-[5-9])').hasMatch(model.toLowerCase());

  Map<String, dynamic> request(String system, List<Turn> history, List<McpTool> tools) => {
    'model': model,
    'messages': [
      {'role': _developer ? 'developer' : 'system', 'content': system},
      for (final t in history) ..._messages(t),
    ],
    if (tools.isNotEmpty)
      'tools': [
        for (final t in tools)
          {
            'type': 'function',
            'function': {'name': t.name, 'description': t.description, 'parameters': objectSchema(t.inputSchema)},
          },
      ],
    if (effortNone) 'reasoning_effort': 'none',
  };

  static List<Map<String, dynamic>> _messages(Turn t) => switch (t) {
    UserTurn(:final text) => [
      {'role': 'user', 'content': text},
    ],
    ModelTurn(:final text, :final calls) => [
      {
        'role': 'assistant',
        'content': text.isEmpty ? null : text,
        if (calls.isNotEmpty)
          'tool_calls': [
            for (final c in calls)
              {
                'id': safeId(c.id, max: 40),
                'type': 'function',
                'function': {'name': c.name, 'arguments': c.bad.isNotEmpty ? c.bad : jsonEncode(c.args)},
              },
          ],
      },
    ],
    ToolTurn(:final results) => [
      for (final r in results) {'role': 'tool', 'tool_call_id': safeId(r.call.id, max: 40), 'content': r.text.isEmpty ? '(no output)' : r.text},
    ],
  };

  LlmReply parse(Map<String, dynamic> j) {
    final choices = j['choices'];
    final ch = choices is List && choices.isNotEmpty && choices.first is Map ? choices.first as Map : const {};
    final m = ch['message'] is Map ? (ch['message'] as Map).cast<String, dynamic>() : const <String, dynamic>{};
    final calls = <ToolCall>[];
    for (final c in (m['tool_calls'] as List? ?? const [])) {
      if (c is! Map || c['function'] is! Map) continue;
      final f = c['function'] as Map;
      final id = '${c['id'] ?? ''}';
      final (args, bad) = argsOf(f['arguments']);
      calls.add(ToolCall('${f['name'] ?? ''}', args, id: id.isEmpty ? null : id, wire: id, kind: kind, bad: bad));
    }
    final refusal = m['refusal'];
    final text = m['content'] is String ? m['content'] as String : (refusal is String ? refusal : '');
    return LlmReply(text.trim(), calls, stop: '${ch['finish_reason'] ?? ''}', kind: kind);
  }

  @override
  Future<LlmReply> send(String system, List<Turn> history, List<McpTool> tools) async {
    final u = Uri.parse('$api/chat/completions');
    final effort = effortNone;
    try {
      return parse(await fetch(u, headers: _headers, body: request(system, history, tools)));
    } on LlmError catch (e) {
      // a model that does not take reasoning_effort "none": once more without it
      if (!effort || e.status != 400 || !e.message.contains('reasoning_effort')) rethrow;
      _noEffort.add(model);
      return parse(await fetch(u, headers: _headers, body: request(system, history, tools)));
    }
  }

  /// A model that answers Chat Completions with tools: not audio, images, speech, embeddings
  /// or the Responses-only ones.
  static bool chatModel(String id) {
    final s = id.toLowerCase();
    if (!(s.startsWith('gpt-') || s.startsWith('chatgpt-') || RegExp(r'^o\d').hasMatch(s))) return false;
    const skip = ['audio', 'realtime', 'transcribe', 'tts', 'image', 'search', 'embedding', 'moderation', 'whisper', 'dall-e', 'live', 'instruct', 'codex', 'cyber', 'computer-use', 'deep-research'];
    if (skip.any(s.contains)) return false;
    if (s.endsWith('-pro') || s.contains('-pro-')) return false;
    // "Chat Completions does not support function calling with GPT-6 Astra or GPT-6.1 Sol"
    if (s.startsWith('gpt-6-astra') || s.startsWith('gpt-6.1-sol')) return false;
    return true;
  }

  @override
  Future<List<String>> models() async {
    final j = await fetch(Uri.parse('$api/models'), headers: _headers, timeout: const Duration(seconds: 20));
    return [
      for (final d in (j['data'] as List? ?? const []))
        if (d is Map && chatModel('${d['id'] ?? ''}')) '${d['id']}',
    ]..sort();
  }

  @override
  Future<String> check() async {
    final n = (await models()).length;
    return 'The key works: $n chat model${n == 1 ? '' : 's'}';
  }
}

// ------------------------------------------------------------------ Gemini

class GeminiProvider extends LlmProvider {
  GeminiProvider(this.key, super.model, {super.client});
  final String key;
  static const api = 'https://generativelanguage.googleapis.com/v1beta';

  @override
  LlmKind get kind => LlmKind.gemini;
  @override
  String get secret => key;
  Map<String, String> get _headers => {'x-goog-api-key': key};

  Map<String, dynamic> request(String system, List<Turn> history, List<McpTool> tools) => {
    'systemInstruction': {
      'parts': [
        {'text': system},
      ],
    },
    'contents': mergeRoles([for (final t in history) _content(t)], 'parts'),
    if (tools.isNotEmpty)
      'tools': [
        {
          'functionDeclarations': [for (final t in tools) declaration(t)],
        },
      ],
  };

  /// One tool as a function declaration: its schema cut to the subset Gemini takes, and none
  /// at all for a tool that takes nothing (an object with no properties is turned away).
  static Map<String, dynamic> declaration(McpTool t) {
    final p = geminiSchema(objectSchema(t.inputSchema));
    final props = p['properties'];
    return {
      'name': t.name,
      'description': t.description.isNotEmpty ? t.description : (t.title.isNotEmpty ? t.title : t.name),
      if (props is Map && props.isNotEmpty) 'parameters': p,
    };
  }

  static Map<String, dynamic> _content(Turn t) => switch (t) {
    UserTurn(:final text) => {
      'role': 'user',
      'parts': [
        {'text': text},
      ],
    },
    // its own answer goes back exactly as it came (thought signatures and all)
    ModelTurn(:final kind, :final raw) when kind == LlmKind.gemini && raw is Map => {...raw.cast<String, dynamic>(), 'role': 'model'},
    ModelTurn(:final text, :final calls) => {
      'role': 'model',
      'parts': [
        if (text.isNotEmpty) {'text': text},
        for (final c in calls)
          {
            'functionCall': {'name': c.name, 'args': c.args},
          },
      ],
    },
    ToolTurn(:final results) => {
      'role': 'user',
      'parts': [
        for (final r in results)
          {
            'functionResponse': {
              'name': r.call.name,
              // the call's own id, exactly, when Gemini gave one
              if (r.call.kind == LlmKind.gemini && r.call.wire.isNotEmpty) 'id': r.call.wire,
              'response': r.isError ? {'error': r.text} : {'output': r.text.isEmpty ? '(no output)' : r.text},
            },
          },
      ],
    },
  };

  LlmReply parse(Map<String, dynamic> j) {
    final cands = j['candidates'];
    final c = cands is List && cands.isNotEmpty && cands.first is Map ? (cands.first as Map).cast<String, dynamic>() : null;
    if (c == null) {
      final fb = j['promptFeedback'];
      return LlmReply('', const [], stop: '${fb is Map ? fb['blockReason'] ?? 'no answer' : 'no answer'}', kind: kind);
    }
    final content = c['content'] is Map ? (c['content'] as Map).cast<String, dynamic>() : const <String, dynamic>{};
    final parts = content['parts'] is List ? content['parts'] as List : const [];
    final text = StringBuffer();
    final calls = <ToolCall>[];
    for (final p in parts) {
      if (p is! Map) continue;
      if (p['text'] is String && p['thought'] != true) text.write(p['text']);
      final fc = p['functionCall'];
      if (fc is Map) {
        final id = '${fc['id'] ?? ''}';
        final (args, bad) = argsOf(fc['args']);
        calls.add(ToolCall('${fc['name'] ?? ''}', args, id: id.isEmpty ? null : id, wire: id, kind: kind, bad: bad));
      }
    }
    return LlmReply(text.toString().trim(), calls, raw: {'role': 'model', 'parts': parts}, stop: '${c['finishReason'] ?? ''}', kind: kind);
  }

  @override
  Future<LlmReply> send(String system, List<Turn> history, List<McpTool> tools) async {
    final m = model.startsWith('models/') ? model.substring(7) : model;
    return parse(await fetch(Uri.parse('$api/models/${Uri.encodeComponent(m)}:generateContent'), headers: _headers, body: request(system, history, tools)));
  }

  /// A Gemini model that generates content (not embeddings, images, speech or video).
  static bool chatModel(String name, List methods) {
    final s = name.toLowerCase();
    if (!s.startsWith('gemini-') || !methods.contains('generateContent')) return false;
    const skip = ['embedding', 'image', 'tts', 'audio', 'live', 'veo', 'aqa', 'computer-use'];
    return !skip.any(s.contains);
  }

  @override
  Future<List<String>> models() async {
    final out = <String>[];
    String? page;
    for (var i = 0; i < 5; i++) {
      final j = await fetch(Uri.parse('$api/models?pageSize=1000${page == null ? '' : '&pageToken=${Uri.encodeQueryComponent(page)}'}'), headers: _headers, timeout: const Duration(seconds: 20));
      for (final m in (j['models'] as List? ?? const [])) {
        if (m is! Map) continue;
        final name = '${m['name'] ?? ''}'.replaceFirst('models/', '');
        if (chatModel(name, m['supportedGenerationMethods'] as List? ?? const [])) out.add(name);
      }
      final next = j['nextPageToken'];
      page = next is String && next.isNotEmpty ? next : null;
      if (page == null) break;
    }
    return out..sort();
  }

  @override
  Future<String> check() async {
    final n = (await models()).length;
    return 'The key works: $n Gemini model${n == 1 ? '' : 's'}';
  }
}

/// A tool schema cut to what Gemini's Schema takes (an OpenAPI subset): unknown keywords go,
/// a ["string", "null"] type becomes string + nullable.
Map<String, dynamic> geminiSchema(Map<String, dynamic> s) {
  const keep = {
    'type', 'format', 'title', 'description', 'nullable', 'enum', 'items', 'maxItems', 'minItems', 'properties', 'required', //
    'minProperties', 'maxProperties', 'minimum', 'maximum', 'minLength', 'maxLength', 'pattern', 'example', 'anyOf', 'propertyOrdering', 'default',
  };
  final out = <String, dynamic>{};
  for (final e in s.entries) {
    if (!keep.contains(e.key)) continue;
    final v = e.value;
    switch (e.key) {
      case 'type':
        if (v is List) {
          final types = [for (final x in v) '$x'];
          final real = types.where((x) => x != 'null').toList();
          if (real.isNotEmpty) out['type'] = real.first;
          if (types.contains('null')) out['nullable'] = true;
        } else {
          out['type'] = v;
        }
      case 'properties':
        if (v is Map) {
          out['properties'] = {
            for (final p in v.entries)
              if (p.value is Map) '${p.key}': geminiSchema((p.value as Map).cast<String, dynamic>()),
          };
        }
      case 'items':
        if (v is Map) out['items'] = geminiSchema(v.cast<String, dynamic>());
      case 'anyOf':
        if (v is List) {
          out['anyOf'] = [
            for (final x in v)
              if (x is Map) geminiSchema(x.cast<String, dynamic>()),
          ];
        }
      case 'enum':
        if (v is List) out['enum'] = [for (final x in v) '$x'];
      case 'required':
        if (v is List) out['required'] = [for (final x in v) '$x'];
      default:
        out[e.key] = v;
    }
  }
  // required names only what is there
  final props = out['properties'];
  if (out['required'] is List && props is Map) out['required'] = [for (final r in out['required'] as List) if (props.containsKey(r)) r];
  return out;
}

/// The provider Settings > MCP has set up, ready to ask; null when it is not set up.
LlmProvider? providerFor(McpSettings s, {http.Client? client}) {
  if (!s.ready) return null;
  return switch (s.provider) {
    LlmKind.ollama => OllamaProvider(s.ollamaUrl, s.model, client: client),
    LlmKind.anthropic => AnthropicProvider(s.keyOf(LlmKind.anthropic), s.model, client: client),
    LlmKind.openai => OpenAiProvider(s.keyOf(LlmKind.openai), s.model, client: client),
    LlmKind.gemini => GeminiProvider(s.keyOf(LlmKind.gemini), s.model, client: client),
  };
}

/// [k]'s provider for listing models and checking the key or server (the model may be unset).
LlmProvider providerOf(LlmKind k, McpSettings s, {http.Client? client}) => switch (k) {
  LlmKind.ollama => OllamaProvider(s.ollamaUrl, s.modelOf(k), client: client),
  LlmKind.anthropic => AnthropicProvider(s.keyOf(k), s.modelOf(k), client: client),
  LlmKind.openai => OpenAiProvider(s.keyOf(k), s.modelOf(k), client: client),
  LlmKind.gemini => GeminiProvider(s.keyOf(k), s.modelOf(k), client: client),
};
