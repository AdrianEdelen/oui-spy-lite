// Settings > MCP, permissions style: MCP itself is a switch, and under it each grant (what the
// model may read and do) is off until a person switches it on; switching on MCP, LOCATION,
// CONTROL or IRREVERSIBLE asks first. The Recon keeps the same switches (SETTINGS > MCP on its
// screen) and is the truth for the ones it keeps: they are read from it and a change here goes
// to it. Then the model provider the MCP tab asks: Ollama on your network, or Claude, OpenAI or
// Gemini with an API key. The cloud disclaimer stays on the page. On a computer with the Recon's
// MCP bridge installed (private for now), AI on this computer: the app's relay and the setup lines.
import 'dart:async';
import 'dart:convert';
import 'dart:io';

import 'package:flutter/material.dart';
import 'package:flutter/services.dart';

import '../data/blue_modes.dart';
import '../data/mcp_grants.dart';
import '../data/mcp_llm.dart';
import '../data/mcp_relay.dart';
import '../data/mcp_settings.dart';
import '../main.dart';
import '../theme.dart';
import 'common.dart';
import '../data/desk.dart' show thisMachine;
import '../data/secrets.dart';
import '../data/steady.dart';
import 'secrets_note.dart';

/// Asks before switching MCP on: the disclaimer, then on or not.
Future<bool> askMcpOn(BuildContext context) => _ask(context, 'Switch MCP on?', '$mcpDisclaimer\n\nNothing is granted until you switch it on below.', yes: 'Switch on', color: C.violet);

/// Asks before a cloud provider is picked: the disclaimer, then use it or not.
Future<bool> askCloud(BuildContext context, LlmKind k) => _ask(context, 'Use ${k.label}?', mcpDisclaimer, yes: 'Use ${k.label}', color: C.amber);

/// Asks before [g] is granted (LOCATION, CONTROL, IRREVERSIBLE).
Future<bool> askGrant(BuildContext context, McpGrant g) =>
    _ask(context, 'Grant ${g.label}?', '${g.ask}\n\nThe Recon keeps it too, until you switch it off.', yes: 'Grant', color: g.key == 'danger' ? C.red : C.amber);

Future<bool> _ask(BuildContext context, String title, String body, {required String yes, required Color color}) async =>
    await showDialog<bool>(
      context: context,
      builder: (c) => AskBox(
        title: Text(title),
        content: Text(body, style: T.body),
        actions: [
          TextButton(
            onPressed: () => Navigator.pop(c, false),
            child: const Text('Cancel', style: TextStyle(color: C.muted)),
          ),
          TextButton(
            onPressed: () => Navigator.pop(c, true),
            child: Text(yes, style: TextStyle(color: color, fontWeight: FontWeight.w600)),
          ),
        ],
      ),
    ) ??
    false;

class McpSettingsView extends StatefulWidget {
  const McpSettingsView({super.key});

  /// Where the Recon's MCP bridge (the firmware's tools/ouispy_mcp_bridge.py) is installed.
  static String get bridgePath {
    final t = bridgePathForTests;
    if (t != null) return t;
    final home = Platform.environment['HOME'] ?? Platform.environment['USERPROFILE'] ?? '~';
    return [home, '.local', 'share', 'ouispy', 'ouispy_mcp_bridge.py'].join(Platform.pathSeparator);
  }

  /// Tests: the bridge's path instead of the one under this user's home.
  @visibleForTesting
  static String? bridgePathForTests;

  /// The bridge is private for now (in the dev repo, not published with the app): AI on this
  /// computer shows only where it is installed, never pointing anyone at a file they cannot get.
  static bool get bridgeInstalled => File(bridgePath).existsSync();

  /// The setup line for each client, with [bridge] the installed bridge.
  static List<(String, String)> setupLines(String bridge) => [
    ('Claude Code', 'claude mcp add --scope user oui-spy-recon -- uv run --script $bridge'),
    (
      'Claude Desktop',
      '"mcpServers": ${jsonEncode({
        'oui-spy-recon': {
          'command': 'uv',
          'args': ['run', '--script', bridge],
        },
      })}',
    ),
    ('Codex', 'codex mcp add oui-spy-recon -- uv run --script $bridge'),
    ('Check it', 'uv run --script $bridge --doctor'),
  ];

  @override
  State<McpSettingsView> createState() => _McpSettingsViewState();
}

class _McpSettingsViewState extends State<McpSettingsView> {
  McpSettings get s => McpSettings.I;
  McpAccess get acc => McpAccess.I;
  late final server = TextEditingController(text: s.ollamaUrl);
  final key = TextEditingController();
  bool showKey = false, replacing = false, checking = false;
  String checked = '';
  bool checkedOk = false;
  Timer? _askT;

  @override
  void initState() {
    super.initState();
    // asked afresh on opening: they may have changed on the Recon's own screen
    if (reconLinked()) unawaited(Board.I.mcpStatus());
    _askT = Timer(const Duration(seconds: 5), () => mounted ? setState(() {}) : null); // "no answer" shows after 5 s
  }

  @override
  void dispose() {
    _askT?.cancel();
    server.dispose();
    key.dispose();
    super.dispose();
  }

  // ------------------------------------------------------------------ MCP and its grants

  Future<void> _setOn(bool v) async {
    if (v && !await askMcpOn(context)) return;
    await acc.set('on', v);
  }

  Future<void> _grant(McpGrant g, bool v) async {
    if (v && g.ask.isNotEmpty && !await askGrant(context, g)) return;
    await acc.set(g.key, v);
  }

  Widget _switch({
    required String id,
    required Widget lead,
    required String title,
    required String sub,
    Color? subColor,
    String? tag,
    bool caps = false,
    required bool value,
    ValueChanged<bool>? onChanged,
    Color? on, // its colour when on: the theme's accent unless given one
  }) => Padding(
    padding: const EdgeInsets.fromLTRB(16, 9, 10, 9),
    child: Row(
      children: [
        lead,
        const SizedBox(width: 12),
        Expanded(
          child: Column(
            crossAxisAlignment: CrossAxisAlignment.start,
            children: [
              Wrap(
                spacing: 8,
                runSpacing: 3,
                crossAxisAlignment: WrapCrossAlignment.center,
                children: [
                  Text(
                    title,
                    style: caps
                        ? TextStyle(fontFamily: mono, fontSize: 12.5, fontWeight: FontWeight.w700, letterSpacing: 1.4, color: value ? (on ?? C.accent) : C.text)
                        : T.item,
                  ),
                  if (tag != null) Tag(tag, color: C.silk),
                ],
              ),
              const SizedBox(height: 3),
              Text(sub, style: T.meta.copyWith(color: subColor, height: 1.35)),
            ],
          ),
        ),
        const SizedBox(width: 10),
        Switch(
          key: ValueKey('mcp-switch-$id'),
          value: value,
          onChanged: onChanged,
          trackColor: WidgetStateProperty.resolveWith((st) => st.contains(WidgetState.selected) ? (on ?? C.accent) : C.panel2),
          trackOutlineColor: WidgetStateProperty.resolveWith((st) => st.contains(WidgetState.selected) ? (on ?? C.accent) : C.line2),
        ),
      ],
    ),
  );

  static const _grantColor = {'loc': C.amber, 'control': C.orange, 'danger': C.red};
  static const _grantIcon = {
    'devices': Ph.devices,
    'drones': Ph.drone,
    'wardrive': Ph.car,
    'sensors': Ph.thermometer,
    'loc': Ph.mapPin,
    'mesh': Ph.graph,
    'files': Ph.fileArchive,
    'control': Ph.slidersHorizontal,
    'danger': Ph.warningOctagon,
  };

  Widget _mcp() {
    final c = Board.I.ctl;
    final here = reconLinked();
    final silent = here && c.mcpOn == null && c.mcpAsked > 0 && clockNow() - c.mcpAsked > 4.5;
    final older = here && c.mcpJson == false;
    final where = !here
        ? 'Kept in this app; a Recon that links brings its own.'
        : silent
        ? "The Recon didn't answer: its firmware may be from before MCP. Update it from Fleet > Firmware."
        : c.mcpOn == null
        ? 'Asking the Recon...'
        : 'Kept on the Recon, the same switch as its SETTINGS > MCP.';
    final n = mcpGrants.where((g) => acc.grants[g.key] ?? false).length;
    final (String state, Color sc) = acc.on ? ('On', C.green) : ('Off', C.silk);
    return Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        SectionHead(
          'MCP',
          trailing: Row(
            children: [
              Dot(sc, size: 7),
              const SizedBox(width: 6),
              Text(state, style: T.meta.copyWith(color: sc)),
            ],
          ),
        ),
        Group(
          children: [
            _switch(
              id: 'on',
              lead: IconTile(Ph.sparkle, acc.on ? C.violet : C.muted),
              title: 'MCP',
              sub: '${acc.on ? 'On: a model can read and act within the grants below.' : 'Off: nothing is answered over MCP.'} $where',
              subColor: silent ? C.amber : null,
              value: acc.on,
              on: C.violet,
              onChanged: _setOn,
            ),
            Padding(
              padding: const EdgeInsets.fromLTRB(16, 9, 16, 11),
              child: Row(
                children: [
                  IconTile(Ph.heartbeat, acc.on ? C.green : C.muted),
                  const SizedBox(width: 12),
                  Expanded(
                    child: Column(
                      crossAxisAlignment: CrossAxisAlignment.start,
                      children: [
                        Text('HEALTH', style: TextStyle(fontFamily: mono, fontSize: 12.5, fontWeight: FontWeight.w700, letterSpacing: 1.4, color: acc.on ? C.green : C.text)),
                        const SizedBox(height: 3),
                        Text('$mcpHealth: always readable while MCP is on.', style: T.meta.copyWith(height: 1.35)),
                      ],
                    ),
                  ),
                ],
              ),
            ),
          ],
        ),
        SectionHead('Grants', trailing: Text('$n of ${mcpGrants.length} granted', style: T.meta.copyWith(color: n > 0 ? C.soft : null))),
        Group(
          edge: acc.granted('danger') ? C.red : null,
          children: [
            for (final g in mcpGrants)
              _switch(
                id: g.key,
                lead: IconTile(_grantIcon[g.key] ?? Ph.check, (acc.grants[g.key] ?? false) ? (_grantColor[g.key] ?? C.accent) : C.muted, size: 34),
                title: g.label,
                caps: true,
                sub: g.what,
                subColor: g.key == 'danger' && (acc.grants[g.key] ?? false) ? C.red : null,
                tag: older && !c.mcpKeeps(g.key) ? 'this app only' : null,
                value: acc.grants[g.key] ?? false,
                on: _grantColor[g.key] ?? C.accent,
                onChanged: (v) => _grant(g, v),
              ),
          ],
        ),
        _note(
          older
              ? "This Recon's firmware keeps MCP, LOCATION and IRREVERSIBLE. The other grants hold for the app's data, and for the Recon's tools through the app, until it is updated."
              : 'Each grant is off until you switch it on, and holds for the app\'s own data and the Recon\'s tools alike. The Recon keeps the same switches; a model can never change them.',
        ),
      ],
    );
  }

  Widget _disclaimer() => Panel(
    margin: const EdgeInsets.fromLTRB(16, 12, 16, 4),
    edge: C.amber,
    child: Row(
      crossAxisAlignment: CrossAxisAlignment.start,
      children: [
        const Icon(Ph.warning, size: 18, color: C.amber),
        const SizedBox(width: 10),
        Expanded(child: Text(mcpDisclaimer, style: T.meta.copyWith(color: C.soft, height: 1.45))),
      ],
    ),
  );

  // ------------------------------------------------------------------ the provider

  Future<void> _saveServer() async {
    FocusScope.of(context).unfocus();
    await s.setOllamaUrl(server.text);
    server.text = s.ollamaUrl;
    if (s.ollamaUrl.isEmpty) return;
    await _check(pickFirst: s.modelOf(LlmKind.ollama).isEmpty);
  }

  Future<void> _saveKey() async {
    final v = key.text.trim();
    if (v.isEmpty) return;
    FocusScope.of(context).unfocus();
    await s.setKey(s.provider, v);
    key.clear();
    setState(() {
      replacing = false;
      showKey = false;
    });
    await _check();
  }

  Future<void> _removeKey() async {
    final k = s.provider;
    if (!await confirm(context, 'Remove the ${k.label} key?', 'It is deleted from $thisMachine. The MCP tab goes until a provider is set up again.', yes: 'Remove')) return;
    await s.setKey(k, '');
    setState(() => checked = '');
  }

  /// That the server answers or the key works (no tokens spent); with [pickFirst], the first
  /// model Ollama has becomes the one used.
  Future<void> _check({bool pickFirst = false}) async {
    final k = s.provider;
    setState(() {
      checking = true;
      checked = '';
    });
    try {
      final p = providerOf(k, s);
      final msg = await p.check();
      if (pickFirst) {
        final list = await p.models();
        if (list.isNotEmpty) await s.setModel(k, list.first);
      }
      if (mounted) {
        setState(() {
          checked = msg;
          checkedOk = true;
        });
      }
    } catch (e) {
      if (mounted) {
        setState(() {
          checked = '$e';
          checkedOk = false;
        });
      }
    } finally {
      if (mounted) setState(() => checking = false);
    }
  }

  Future<void> _pickModel() async {
    final k = s.provider;
    final picked = await showSheet<String>(
      context: context,
      isScrollControlled: true,
      builder: (c) => _ModelSheet(kind: k, current: s.modelOf(k)),
    );
    if (picked != null && picked.trim().isNotEmpty) await s.setModel(k, picked.trim());
  }

  Widget _provider() {
    final k = s.provider;
    final ready = s.ready;
    return Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        SectionHead(
          'Model provider',
          trailing: Row(
            children: [
              Dot(ready ? C.green : C.amber, size: 7),
              const SizedBox(width: 6),
              Text(ready ? 'Set up' : 'Not set up', style: T.meta.copyWith(color: ready ? C.green : C.amber)),
            ],
          ),
        ),
        Padding(
          padding: const EdgeInsets.fromLTRB(16, 0, 16, 8),
          child: Seg<LlmKind>(
            items: [for (final x in LlmKind.values) (x, x.label)],
            value: k,
            color: C.violet,
            onChanged: (v) async {
              if (v == k || (v.cloud && !await askCloud(context, v))) return;
              await s.setProvider(v);
              setState(() {
                checked = '';
                replacing = false;
                key.clear();
              });
            },
          ),
        ),
        Panel(
          margin: const EdgeInsets.fromLTRB(16, 0, 16, 8),
          child: Column(
            crossAxisAlignment: CrossAxisAlignment.stretch,
            children: [
              if (k == LlmKind.ollama) ...[
                TextField(
                  controller: server,
                  style: T.row,
                  keyboardType: TextInputType.url,
                  autocorrect: false,
                  onSubmitted: (_) => _saveServer(),
                  decoration: const InputDecoration(labelText: 'Ollama server', hintText: 'http://<your computer>:11434'),
                ),
                const SizedBox(height: 8),
                Text('A computer on your network running Ollama. A bare address gets port 11434.', style: T.meta.copyWith(height: 1.4)),
                const SizedBox(height: 12),
                Btn('Save server', icon: Ph.hardDrives, kind: BtnKind.filled, color: C.violet, expand: true, onTap: _saveServer),
              ] else if (s.hasKey(k) && !replacing) ...[
                Row(
                  children: [
                    const IconTile(Ph.key, C.green, size: 32),
                    const SizedBox(width: 12),
                    Expanded(
                      child: Column(
                        crossAxisAlignment: CrossAxisAlignment.start,
                        children: [
                          Text('${k.company} API key', style: T.item),
                          const SizedBox(height: 2),
                          Secrets.problem.value == null
                              ? Text('Saved in secure storage on $thisMachine', style: T.meta.copyWith(color: C.green))
                              : Text('Kept until the app quits', style: T.meta.copyWith(color: C.amber)),
                        ],
                      ),
                    ),
                  ],
                ),
                const SizedBox(height: 12),
                Row(
                  children: [
                    Expanded(child: Btn('Replace', icon: Ph.arrowsClockwise, expand: true, color: C.violet, onTap: () => setState(() => replacing = true))),
                    const SizedBox(width: 8),
                    Expanded(child: Btn('Remove', icon: Ph.trash, expand: true, color: C.red, onTap: _removeKey)),
                  ],
                ),
                const SecretsNote(),
              ] else ...[
                TextField(
                  controller: key,
                  style: T.row,
                  obscureText: !showKey,
                  autocorrect: false,
                  enableSuggestions: false,
                  onSubmitted: (_) => _saveKey(),
                  decoration: InputDecoration(
                    labelText: '${k.company} API key',
                    suffixIcon: IconButton(
                      icon: Icon(showKey ? Ph.eyeSlash : Ph.eye, color: C.muted, size: 19),
                      onPressed: () => setState(() => showKey = !showKey),
                    ),
                  ),
                ),
                const SizedBox(height: 8),
                Text('Kept in secure storage on $thisMachine, sent only to ${k.company}.', style: T.meta.copyWith(height: 1.4)),
                const SecretsNote(),
                const SizedBox(height: 12),
                Row(
                  children: [
                    Expanded(child: Btn('Save key', icon: Ph.key, kind: BtnKind.filled, color: C.violet, expand: true, onTap: _saveKey)),
                    if (replacing) ...[const SizedBox(width: 8), Expanded(child: Btn('Cancel', expand: true, kind: BtnKind.ghost, color: C.soft, onTap: () => setState(() => replacing = false)))],
                  ],
                ),
              ],
            ],
          ),
        ),
        Group(
          children: [
            Tile(
              icon: Ph.cube,
              color: s.model.isEmpty ? C.amber : C.violet,
              title: 'Model',
              subtitle: Text(
                s.model.isEmpty ? (k == LlmKind.ollama ? 'Pick one of the models on your server' : 'Pick one') : s.model,
                style: s.model.isEmpty ? T.meta.copyWith(color: C.amber) : T.code.copyWith(color: C.text, fontSize: 13),
              ),
              onTap: _pickModel,
            ),
            Tile(
              icon: Ph.plugsConnected,
              color: checked.isEmpty ? C.muted : (checkedOk ? C.green : C.red),
              title: checking ? 'Checking...' : 'Check',
              subtitle: Text(
                checked.isNotEmpty ? checked : (k == LlmKind.ollama ? 'That the server answers' : 'That the key works (no tokens spent)'),
                style: T.meta.copyWith(color: checked.isEmpty ? null : (checkedOk ? C.green : C.red), height: 1.35),
              ),
              trailing: checking ? const SizedBox(width: 16, height: 16, child: CircularProgressIndicator(strokeWidth: 1.8, color: C.violet)) : null,
              onTap: checking || (k == LlmKind.ollama ? s.ollamaUrl.isEmpty : !s.hasKey(k)) ? null : _check,
            ),
          ],
        ),
        _privacy(k),
      ],
    );
  }

  Widget _privacy(LlmKind k) {
    final c = k.cloud ? C.amber : C.green;
    return Panel(
      margin: const EdgeInsets.fromLTRB(16, 4, 16, 8),
      edge: c,
      child: Row(
        crossAxisAlignment: CrossAxisAlignment.start,
        children: [
          Icon(k.cloud ? Ph.cloud : Ph.houseLine, size: 18, color: c),
          const SizedBox(width: 10),
          Expanded(
            child: Text(
              k.cloud
                  ? '${k.label} runs in ${k.company}\'s cloud: it receives your questions and everything the model reads over MCP within '
                        'the grants (the app\'s data, what the Recon\'s commands print; positions only with LOCATION). Ollama keeps all of it on your network.'
                  : 'Ollama runs on a computer on your network: your questions and everything the model reads stay there.',
              style: T.meta.copyWith(color: C.soft, height: 1.45),
            ),
          ),
        ],
      ),
    );
  }

  Widget _note(String t) => Padding(
    padding: const EdgeInsets.fromLTRB(20, 0, 20, 4),
    child: Text(t, style: T.meta.copyWith(height: 1.4)),
  );

  // ------------------------------------------------------------------ AI on this computer
  Widget _desktopAi() {
    final r = McpRelay.I;
    final bridge = McpSettingsView.bridgePath;
    final (String state, Color sc) = r.running ? ('Relaying', C.green) : ('Not relaying', C.silk);
    return Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        SectionHead(
          'AI on this computer',
          trailing: Row(
            children: [
              Dot(sc, size: 7),
              const SizedBox(width: 6),
              Text(state, style: T.meta.copyWith(color: sc)),
            ],
          ),
        ),
        Group(
          children: [
            Padding(
              padding: const EdgeInsets.fromLTRB(16, 10, 16, 10),
              child: Row(
                crossAxisAlignment: CrossAxisAlignment.start,
                children: [
                  IconTile(Ph.terminalWindow, r.running ? C.green : C.muted),
                  const SizedBox(width: 12),
                  Expanded(
                    child: Text(
                      r.running
                          ? 'Claude Code, Claude Desktop, Codex and other MCP clients on this computer reach the Recon through this app '
                                'while Board on USB holds its port (${r.relayed} ${r.relayed == 1 ? 'call' : 'calls'} so far). The grants above hold for them.'
                          : 'With MCP on and the Recon on USB (Board on USB), this app relays for MCP clients on this computer. Without '
                                'the app, the bridge opens the Recon\'s USB port itself, only during a call.',
                      style: T.meta.copyWith(height: 1.4),
                    ),
                  ),
                ],
              ),
            ),
            Padding(
              padding: const EdgeInsets.fromLTRB(16, 0, 16, 10),
              child: Row(
                crossAxisAlignment: CrossAxisAlignment.start,
                children: [
                  const IconTile(Ph.checkCircle, C.green),
                  const SizedBox(width: 12),
                  Expanded(
                    child: Text(
                      'The bridge is installed: $bridge. It needs uv (docs.astral.sh/uv), which brings its Python and libraries.',
                      style: T.meta.copyWith(height: 1.4),
                    ),
                  ),
                ],
              ),
            ),
            for (final (who, line) in McpSettingsView.setupLines(bridge)) _setupRow(who, line),
          ],
        ),
      ],
    );
  }

  Widget _setupRow(String who, String line) => Padding(
    padding: const EdgeInsets.fromLTRB(16, 4, 8, 8),
    child: Row(
      crossAxisAlignment: CrossAxisAlignment.start,
      children: [
        Expanded(
          child: Column(
            crossAxisAlignment: CrossAxisAlignment.start,
            children: [
              Text(who.toUpperCase(), style: TextStyle(fontFamily: mono, fontSize: 11.5, fontWeight: FontWeight.w700, letterSpacing: 1.2, color: C.soft)),
              const SizedBox(height: 3),
              SelectableText(line, style: T.code.copyWith(color: C.text, fontSize: 12)),
            ],
          ),
        ),
        IconButton(
          tooltip: 'Copy',
          icon: Icon(Ph.copy, size: 18, color: C.accent),
          onPressed: () {
            Clipboard.setData(ClipboardData(text: line));
            showToast(context, SnackBar(content: Text('$who line copied')));
          },
        ),
      ],
    ),
  );

  @override
  Widget build(BuildContext context) => ReconPage(
    maxWidth: deskPageW,
    title: 'MCP',
    body: ListenableBuilder(
      listenable: Listenable.merge([Board.I, s, acc, App.I.m]),
      builder: (context, _) => ListView(
        padding: const EdgeInsets.only(bottom: 40),
        children: [
          Padding(
            padding: const EdgeInsets.fromLTRB(20, 6, 20, 0),
            child: Text(
              'MCP (Model Context Protocol) lets a language model read what you grant here (the app\'s devices, drones, wardrive, '
              'sensors and mesh, and the Recon) and act on it. Ask, read reports and get intel in the MCP tab.',
              style: T.body.copyWith(fontSize: 13.5),
            ),
          ),
          _disclaimer(),
          _mcp(),
          _provider(),
          _note('The MCP tab shows while MCP is on and a provider is set up here.'),
          if ((Platform.isMacOS || Platform.isLinux || Platform.isWindows) && McpSettingsView.bridgeInstalled) _desktopAi(),
        ],
      ),
    ),
  );
}

/// The models to pick from: the provider's own list (Claude's four), and any name typed in.
class _ModelSheet extends StatefulWidget {
  const _ModelSheet({required this.kind, required this.current});
  final LlmKind kind;
  final String current;
  @override
  State<_ModelSheet> createState() => _ModelSheetState();
}

class _ModelSheetState extends State<_ModelSheet> {
  late final Future<List<String>> _list = providerOf(widget.kind, McpSettings.I).models();

  @override
  Widget build(BuildContext context) => SafeArea(
    child: ConstrainedBox(
      constraints: BoxConstraints(maxHeight: sheetHeight(context, 0.75)),
      child: FutureBuilder<List<String>>(
        future: _list,
        builder: (c, snap) => ListView(
          shrinkWrap: true,
          children: [
            Padding(
              padding: const EdgeInsets.fromLTRB(16, 0, 16, 8),
              child: Text('${widget.kind.label.toUpperCase()} MODELS', style: T.label),
            ),
            if (snap.connectionState != ConnectionState.done)
              const Padding(
                padding: EdgeInsets.all(24),
                child: Center(child: CircularProgressIndicator(color: C.violet)),
              )
            else if (snap.hasError)
              Padding(
                padding: const EdgeInsets.fromLTRB(16, 4, 16, 12),
                child: Text('${snap.error}', style: T.meta.copyWith(color: C.red, height: 1.4)),
              )
            else if (snap.data!.isEmpty)
              Padding(
                padding: const EdgeInsets.fromLTRB(16, 4, 16, 12),
                child: Text('No models came back.', style: T.meta),
              )
            else
              for (final m in snap.data!)
                ListTile(
                  leading: IconTile(Ph.cube, m == widget.current ? C.violet : C.muted, size: 32),
                  title: Text(m, style: T.code.copyWith(color: C.text, fontSize: 13.5)),
                  subtitle: m == widget.kind.defaultModel ? Text('Default', style: T.meta) : null,
                  trailing: m == widget.current ? const Icon(Ph.check, color: C.violet) : null,
                  onTap: () => Navigator.pop(c, m),
                ),
            ListTile(
              leading: const IconTile(Ph.textT, C.muted, size: 32),
              title: const Text('Type a model name'),
              onTap: () async {
                final v = await askText(c, 'Model name', widget.current, hint: widget.kind == LlmKind.ollama ? 'qwen3:8b' : widget.kind.defaultModel);
                if (v != null && v.isNotEmpty && c.mounted) Navigator.pop(c, v);
              },
            ),
          ],
        ),
      ),
    ),
  );
}
