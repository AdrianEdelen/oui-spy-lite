// Settings > MCP: which model provider answers in the MCP tab, and how to reach it. The
// provider, the Ollama server and the model picked for each go in the app's preferences; API
// keys only ever in the phone's secure storage (Android's Keystore, Apple's Keychain, the
// desktop's secret service), never in preferences and never in a log.
import 'package:flutter/foundation.dart';
import 'package:flutter_secure_storage/flutter_secure_storage.dart';
import 'package:shared_preferences/shared_preferences.dart';

import 'secrets.dart';

enum LlmKind { ollama, anthropic, openai, gemini }

extension LlmKindInfo on LlmKind {
  /// The name the app shows.
  String get label => switch (this) {
    LlmKind.ollama => 'Ollama',
    LlmKind.anthropic => 'Claude',
    LlmKind.openai => 'OpenAI',
    LlmKind.gemini => 'Gemini',
  };

  /// Who runs it.
  String get company => switch (this) {
    LlmKind.ollama => 'your Ollama server',
    LlmKind.anthropic => 'Anthropic',
    LlmKind.openai => 'OpenAI',
    LlmKind.gemini => 'Google',
  };

  /// Runs in someone else's cloud (everything else is Ollama, on your own network).
  bool get cloud => this != LlmKind.ollama;

  /// The model until one is picked ('' for Ollama: its models are whatever the server has).
  String get defaultModel => switch (this) {
    LlmKind.ollama => '',
    LlmKind.anthropic => 'claude-sonnet-5-5',
    // OpenAI's Chat Completions function calling is documented on GPT-5.6 Terra
    LlmKind.openai => 'gpt-5.6-terra',
    LlmKind.gemini => 'gemini-4-hydrogen',
  };
}

/// The Ollama server as typed, made into a base URL: a bare host gets http:// and Ollama's
/// port, a trailing slash or /api goes.
String ollamaBase(String typed) {
  var s = typed.trim();
  if (s.isEmpty) return '';
  if (!s.contains('://')) {
    final host = s.split('/').first;
    final bracketed = host.startsWith('[');
    final hasPort = bracketed ? host.contains(']:') : host.contains(':');
    s = 'http://${hasPort ? s : s.replaceFirst(host, '$host:11434')}';
  }
  s = s.replaceFirst(RegExp(r'/+$'), '');
  if (s.endsWith('/api')) s = s.substring(0, s.length - 4);
  return s;
}

class McpSettings extends ChangeNotifier {
  McpSettings({FlutterSecureStorage? secrets}) : _secrets = secrets ?? const FlutterSecureStorage(mOptions: MacOsOptions(usesDataProtectionKeychain: false));

  /// The app's settings (a test sets its own).
  static McpSettings I = McpSettings();

  final FlutterSecureStorage _secrets;
  SharedPreferences? _p;

  LlmKind provider = LlmKind.ollama;
  String ollamaUrl = '';
  final _models = <LlmKind, String>{};
  // read from secure storage at load and kept for the requests; never written anywhere else
  final _keys = <LlmKind, String>{};

  static String _keyName(LlmKind k) => 'mcp.key.${k.name}';

  String modelOf(LlmKind k) {
    final m = _models[k] ?? '';
    return m.isNotEmpty ? m : k.defaultModel;
  }

  String get model => modelOf(provider);
  bool hasKey(LlmKind k) => (_keys[k] ?? '').isNotEmpty;

  /// The API key for [k] ('' when none): for the provider's requests only.
  String keyOf(LlmKind k) => _keys[k] ?? '';

  /// Set up enough to ask: Ollama needs its server and a model, the cloud ones a key.
  bool readyFor(LlmKind k) => modelOf(k).isNotEmpty && (k == LlmKind.ollama ? ollamaUrl.isNotEmpty : hasKey(k));
  bool get ready => readyFor(provider);

  /// The provider and model in a few words ('' when not set up): the model alone when its
  /// name already says whose it is (claude-..., gemini-...).
  String get summary => !ready
      ? ''
      : model.toLowerCase().contains(provider.label.toLowerCase())
      ? model
      : '${provider.label} · $model';

  Future<void> load() async {
    final p = _p = await SharedPreferences.getInstance();
    provider = LlmKind.values.firstWhere((k) => k.name == p.getString('mcpProvider'), orElse: () => LlmKind.ollama);
    ollamaUrl = p.getString('mcpOllamaUrl') ?? '';
    for (final k in LlmKind.values) {
      _models[k] = p.getString('mcpModel.${k.name}') ?? '';
      if (!k.cloud) continue;
      try {
        _keys[k] = await Secrets.get(_secrets, _keyName(k)) ?? '';
      } catch (_) {
        // the store could not be read (a restored backup on another phone, a Linux desktop with
        // no keyring or a locked one: Secrets.problem says so): set it again
        _keys[k] = '';
      }
    }
    notifyListeners();
  }

  Future<SharedPreferences> get _prefs async => _p ??= await SharedPreferences.getInstance();

  Future<void> setProvider(LlmKind k) async {
    provider = k;
    await (await _prefs).setString('mcpProvider', k.name);
    notifyListeners();
  }

  Future<void> setOllamaUrl(String typed) async {
    ollamaUrl = ollamaBase(typed);
    await (await _prefs).setString('mcpOllamaUrl', ollamaUrl);
    notifyListeners();
  }

  Future<void> setModel(LlmKind k, String m) async {
    _models[k] = m.trim();
    await (await _prefs).setString('mcpModel.${k.name}', m.trim());
    notifyListeners();
  }

  /// Keeps [key] for [k] in secure storage; '' removes it. Should the store fail (a Linux desktop
  /// with no keyring), the key still works until the app quits, and Secrets.problem says why it
  /// is not kept after.
  Future<void> setKey(LlmKind k, String key) async {
    final v = key.trim();
    try {
      await Secrets.put(_secrets, _keyName(k), v);
    } catch (_) {
      // it works until the app quits; Secrets.problem says why it is not kept after
    }
    _keys[k] = v;
    notifyListeners();
  }
}
