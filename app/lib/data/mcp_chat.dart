// The MCP tab's conversation. A question goes to the model provider set up in Settings > MCP
// with the tools a person's grants allow: the app's own data (mcp_app_tools.dart) and, with a
// Recon linked, the Recon's own tools (tools/list from its MCP server, over the console). Each
// call the model asks for runs (the Recon's through tools/call) and its result goes back, up to
// [McpChat.maxSteps] rounds a question. With LOCATION off every position is taken out of what
// the model is sent, the conversation so far included. Kept in memory for the app's session;
// Clear starts over.
import 'package:flutter/foundation.dart';

import 'mcp.dart';
import 'mcp_app_tools.dart';
import 'mcp_grants.dart';
import 'mcp_llm.dart';
import 'mcp_settings.dart';
import 'updater.dart' show appVersion;

/// The Recon's own words on how to use it (rb_mcp.cpp), for when its initialize answer
/// brings none.
const reconInstructions =
    "OUI SPY Recon: a handheld ESP32-S3 (screen, a long-range ESP-NOW mesh, the phone's Bluetooth link, GPS "
    'from the phone or onboard) with an ESP32-C5 co-processor that scans BLE, Wi-Fi 2.4 and 5 GHz and 802.15.4, receives '
    '5.8 GHz FPV video and reads Grove sensors. Start with recon_status. recon_command runs any console command, '
    'so it can do anything a person can; a command run with no or wrong arguments prints its usage. The screen is '
    '320x172 (uitap x y, uiswipe l|r|d). Sightings and detections stream to the phone app.';

/// What the person has granted, in a sentence for a system prompt.
String grantsLine(McpAccess a) {
  final yes = [for (final g in mcpGrants) if (a.granted(g.key)) g.label];
  final no = [for (final g in mcpGrants) if (!a.granted(g.key)) g.label];
  return 'Granted: ${yes.isEmpty ? 'nothing but device health' : yes.join(', ')}. Not granted: ${no.isEmpty ? 'nothing' : no.join(', ')}. '
      'Device health (battery, modes, links, uptime) is always readable. A tool outside the grants is refused: say which grant it '
      'would need (the person can give it in Settings > MCP) and do not try to get around it.';
}

/// What positions the model gets, in a sentence for a system prompt.
String locationLine(McpAccess a) => a.loc
    ? 'LOCATION is granted: positions are included.'
    : 'LOCATION is not granted: every position reads [location off]. Say so, and do not guess where anything is.';

/// The system prompt: what the app and the Recon are (the Recon's own instructions, from its
/// MCP server), what is granted, and how to go about it.
String mcpSystemPrompt(String instructions, McpAccess a, {bool recon = true}) => [
  "You are the assistant in the OUI SPY phone app, reached over MCP. You answer from the app's own data (the app_* tools: "
      'devices, alerts, probes, names, drones, wardrive, sensors, mesh, places)'
      "${recon ? " and act through the person's OUI SPY Recon (its own tools, over the phone's link to it)." : '. No Recon is linked now: its tools are not on offer.'}",
  if (recon) instructions.trim().isNotEmpty ? instructions.trim() : reconInstructions,
  grantsLine(a),
  locationLine(a),
  'Start with ${recon ? 'recon_status' : 'app_health'} to see things as they are now. Use the tools rather than guessing, and say what they reported.',
  'Answer briefly in plain text: short paragraphs or simple "- " lists, no tables, no headings, no emojis.',
  "MCP's settings are the person's alone (SETTINGS > MCP on the Recon, Settings > MCP in the app): never try to change "
      'them. Irreversible commands (wipe, firmware, the mesh key, forgetting phones) are refused unless the person allowed '
      'them there; when one is refused, say so and stop.',
].join('\n\n');

/// [turns] as a model may be sent them with LOCATION off: every position out of the questions,
/// the tool results and the earlier answers (whose own messages are rebuilt from their text).
/// The turns from [current] on (the question under way, asked with LOCATION off) stay as they
/// are but for the tool results.
List<Turn> withoutPositions(List<Turn> turns, int current) {
  final calls = <ToolCall, ToolCall>{};
  ToolCall bare(ToolCall c) => calls[c] ??= ToolCall(c.name, (hidePositionsIn(c.args) as Map).cast<String, dynamic>(), id: c.id);
  return [
    for (final (i, t) in turns.indexed)
      switch (t) {
        UserTurn(:final text) => UserTurn(hidePositions(text)),
        ModelTurn() when i >= current => t,
        ModelTurn(:final text, calls: final cs) => ModelTurn(hidePositions(text), [for (final c in cs) bare(c)]),
        ToolTurn(:final results) => ToolTurn([
          for (final r in results) ToolOutcome(i >= current ? r.call : (calls[r.call] ?? bare(r.call)), hidePositions(r.text), isError: r.isError),
        ]),
      },
  ];
}

/// One row of the conversation as the MCP tab shows it.
sealed class ChatItem {}

/// The person's question.
class AskItem extends ChatItem {
  AskItem(this.text);
  final String text;
}

/// The model's words.
class ReplyItem extends ChatItem {
  ReplyItem(this.text, this.who);
  final String text;

  /// The model, as the app names it.
  final String who;
}

/// A tool the model ran on the Recon, and what it gave back.
class ToolItem extends ChatItem {
  ToolItem(this.name, this.args);
  final String name;
  final Map<String, dynamic> args;
  String result = '';
  bool done = false, error = false;
}

/// A note from the app: an error, or why it stopped.
class NoteItem extends ChatItem {
  NoteItem(this.text, {this.error = false});
  final String text;
  final bool error;
}

class McpChat extends ChangeNotifier {
  /// The app's conversation (a test makes its own).
  static McpChat I = McpChat();

  /// The linked Recon's MCP client, the provider set up, whether a Recon is linked (its tools
  /// on offer), the grants, the app's data, and what to do when the Recon says MCP is off:
  /// main.dart wires them.
  McpClient? Function() client = () => null;
  LlmProvider? Function() provider = () => null;
  bool Function() linked = () => false;
  McpAccess Function() access = () => McpAccess.I;
  McpData? Function() data = () => null;
  void Function()? onMcpOff;

  /// Rounds a question may take: each is one answer from the model and the tools it asked for.
  static const maxSteps = 12;

  final items = <ChatItem>[];
  final _turns = <Turn>[];
  var _round = <ToolOutcome>[]; // the results of the round under way

  bool busy = false;

  /// What is going on while busy, in a few words.
  String status = '';
  int _gen = 0; // a Stop or Clear mid-question: what was under way is dropped

  /// The conversation as the model sees it.
  @visibleForTesting
  List<Turn> get turns => List.unmodifiable(_turns);

  void _say(String s) {
    status = s;
    notifyListeners();
  }

  Future<void> ask(String question) async {
    final q = question.trim();
    if (q.isEmpty || busy) return;
    final gen = ++_gen;
    bool live() => gen == _gen;
    busy = true;
    items.add(AskItem(q));
    _say('Getting ready');
    try {
      final acc = access();
      if (!acc.on) throw LlmError('MCP is off: switch it on in Settings > MCP.');
      final llm = provider();
      if (llm == null) throw LlmError('No model provider is set up: Settings > MCP.');
      final d = data();
      // the Recon's tools, when one is linked and answers MCP; without them the app's data still answers
      var mcp = linked() ? client() : null;
      if (mcp != null && !mcp.ready) {
        _say('Reaching the Recon');
        try {
          await mcp.connect(version: appVersion);
        } on McpError catch (e) {
          if (!live()) return;
          if (e.off) onMcpOff?.call();
          items.add(NoteItem("The Recon's tools are not on offer: ${mcpWhy(e)}"));
          mcp = null;
        }
        if (!live()) return;
      }
      final recon = mcp != null && mcp.ready;
      final tools = [
        if (d != null) for (final t in appToolsFor(acc)) t.mcp,
        if (recon) ...mcp.tools,
      ];
      final system = mcpSystemPrompt(mcp?.instructions ?? '', acc, recon: recon);
      _turns.add(UserTurn(q));
      final current = _turns.length - 1;
      for (var step = 1; ; step++) {
        _say('Thinking');
        final out = acc.loc ? List.of(_turns) : withoutPositions(_turns, current);
        final r = await llm.send(acc.loc ? system : hidePositions(system), out, tools);
        if (!live()) return;
        if (r.empty) {
          items.add(NoteItem(r.stop.isEmpty ? 'The model gave no answer.' : 'The model gave no answer (${r.stop}).', error: true));
          break;
        }
        _turns.add(r.turn);
        final text = tidy(r.text);
        if (text.isNotEmpty) items.add(ReplyItem(text, llm.model.isEmpty ? llm.kind.label : llm.model));
        if (r.calls.isEmpty) break;
        _round = [];
        var lost = false;
        for (final c in r.calls) {
          final row = ToolItem(c.name, c.args);
          items.add(row);
          _say('Running ${c.name}');
          final (o, linkLost) = await _run(recon ? mcp : null, d, acc, c);
          if (!live()) return;
          row
            ..result = o.text
            ..error = o.isError
            ..done = true;
          _round.add(o);
          lost |= linkLost;
        }
        _turns.add(ToolTurn(_round));
        _round = [];
        if (lost) {
          items.add(NoteItem("The Recon's link dropped. Ask again once it is back.", error: true));
          break;
        }
        if (step >= maxSteps) {
          items.add(NoteItem('Stopped after $maxSteps rounds. Ask it to carry on.'));
          break;
        }
      }
    } on McpError catch (e) {
      if (live()) {
        items.add(NoteItem(mcpWhy(e), error: true));
        if (e.off) onMcpOff?.call();
      }
    } on LlmError catch (e) {
      if (live()) items.add(NoteItem(e.message, error: true));
    } catch (e) {
      if (live()) items.add(NoteItem('$e', error: true));
    } finally {
      if (live()) {
        _settle();
        busy = false;
        status = '';
        notifyListeners();
      }
    }
  }

  /// One call: an app tool here, a Recon tool on the Recon, both within the grants; also
  /// whether the Recon's link was gone (no point asking it more). With LOCATION off what comes
  /// back has its positions taken out.
  Future<(ToolOutcome, bool)> _run(McpClient? mcp, McpData? d, McpAccess acc, ToolCall c) async {
    if (c.bad.isNotEmpty) return (ToolOutcome(c, 'Not run: its arguments were not a JSON object.', isError: true), false);
    if (c.name.startsWith('app_')) {
      if (d == null) return (ToolOutcome(c, "Not run: the app's data is not available here.", isError: true), false);
      final r = await runAppTool(d, c.name, c.args);
      return (ToolOutcome(c, r.text, isError: r.error), false);
    }
    if (mcp == null || !mcp.tools.any((t) => t.name == c.name)) {
      return (ToolOutcome(c, 'Not run: there is no tool named "${c.name}" now.', isError: true), false);
    }
    final why = reconRefusal(acc, c.name, c.args);
    if (why != null) return (ToolOutcome(c, 'Not allowed: $why.', isError: true), false);
    try {
      final r = await mcp.call(c.name, c.args);
      return (ToolOutcome(c, acc.loc ? r.text : hidePositions(r.text), isError: r.isError), false);
    } on McpError catch (e) {
      if (e.off) onMcpOff?.call();
      return (ToolOutcome(c, 'MCP error: ${e.message}', isError: true), e.code == McpError.notLinked);
    }
  }

  /// The record left whole for the next question: a question the model never answered comes
  /// off it, and calls left without a result (stopped) get one each.
  void _settle() {
    if (_turns.isEmpty) return;
    final last = _turns.last;
    if (last is UserTurn) {
      _turns.removeLast();
    } else if (last is ModelTurn && last.calls.isNotEmpty) {
      _turns.add(
        ToolTurn([
          for (final c in last.calls) _round.where((o) => identical(o.call, c)).firstOrNull ?? ToolOutcome(c, 'Not run: the person stopped it.', isError: true),
        ]),
      );
    }
    _round = [];
  }

  /// Stops the question under way: what it was waiting for is dropped.
  void stop() {
    if (!busy) return;
    _gen++;
    _settle();
    for (final it in items) {
      if (it is ToolItem && !it.done) {
        it
          ..done = true
          ..error = true
          ..result = 'Stopped before it finished.';
      }
    }
    items.add(NoteItem('Stopped.'));
    busy = false;
    status = '';
    notifyListeners();
  }

  /// A new conversation.
  void clear() {
    _gen++;
    items.clear();
    _turns.clear();
    _round = [];
    busy = false;
    status = '';
    notifyListeners();
  }
}

/// An MCP failure in a sentence for the person.
String mcpWhy(McpError e) {
  if (e.off) return 'MCP is off on the Recon. Switch it on in Settings > MCP, or SETTINGS > MCP on the Recon.';
  if (e.timedOut) return "The Recon didn't answer over MCP. Its firmware may be from before MCP.";
  if (e.code == McpError.notLinked) return e.message;
  return 'MCP error ${e.code}: ${e.message}';
}

/// Whether the MCP tab is there: MCP on (the Recon's switch while one is linked, else the
/// app's own) and a model provider set up.
class McpGate extends ValueNotifier<bool> {
  McpGate() : super(false);
  static final I = McpGate();
  McpAccess? _access;
  McpSettings? _settings;

  void watch(McpAccess access, McpSettings settings) {
    _access?.removeListener(_check);
    _settings?.removeListener(_check);
    _access = access..addListener(_check);
    _settings = settings..addListener(_check);
    _check();
  }

  void _check() => value = (_access?.on ?? false) && (_settings?.ready ?? false);
}

// ------------------------------------------------------------------ the model's text

/// The model's text as the app shows it: no emojis (whatever it sent), no heading marks, its
/// bullets as "- ".
String tidy(String s) {
  final lines = noEmoji(s).replaceAll('\r', '').split('\n');
  final out = [
    for (final l in lines)
      if (RegExp(r'^\s{0,3}#{1,6}\s+').firstMatch(l) case final h?)
        l.substring(h.end)
      else if (RegExp(r'^(\s*)[*+]\s+').firstMatch(l) case final b?)
        '${b[1]}- ${l.substring(b.end)}'
      else
        l,
  ];
  return out.join('\n').replaceAll(RegExp(r'\n{3,}'), '\n\n').trim();
}

// Emoji drawn by default (Unicode's Emoji_Presentation in the BMP); everything from U+1F000 up
// to U+1FAFF is taken as emoji too.
const _bmpEmoji = {
  0x231A, 0x231B, 0x23E9, 0x23EA, 0x23EB, 0x23EC, 0x23F0, 0x23F3, 0x25FD, 0x25FE, 0x2614, 0x2615, 0x267F, 0x2693, 0x26A1, //
  0x26AA, 0x26AB, 0x26BD, 0x26BE, 0x26C4, 0x26C5, 0x26CE, 0x26D4, 0x26EA, 0x26F2, 0x26F3, 0x26F5, 0x26FA, 0x26FD, 0x2705, //
  0x270A, 0x270B, 0x2728, 0x274C, 0x274E, 0x2753, 0x2754, 0x2755, 0x2757, 0x2795, 0x2796, 0x2797, 0x27B0, 0x27BF, 0x2B1B, //
  0x2B1C, 0x2B50, 0x2B55,
};

bool _isEmoji(int r) =>
    (r >= 0x1F000 && r <= 0x1FAFF) ||
    (r >= 0x2648 && r <= 0x2653) ||
    (r >= 0xE0020 && r <= 0xE007F) || // tag sequences (subdivision flags)
    r == 0xFE0F ||
    r == 0xFE0E ||
    r == 0x200D ||
    r == 0x20E3 ||
    _bmpEmoji.contains(r);

/// [s] with every emoji taken out (a symbol followed by the emoji selector too), each taking
/// one space beside it along.
String noEmoji(String s) {
  final rs = s.runes.toList();
  final out = StringBuffer();
  var last = 0x0A;
  var eatSpace = false;
  for (var i = 0; i < rs.length; i++) {
    final r = rs[i];
    final next = i + 1 < rs.length ? rs[i + 1] : 0;
    final keycap = (r >= 0x30 && r <= 0x39) || r == 0x23 || r == 0x2A;
    if (_isEmoji(r) || (next == 0xFE0F && !keycap)) {
      if (last == 0x20 || last == 0x0A) eatSpace = true;
      continue;
    }
    if (eatSpace && r == 0x20) {
      eatSpace = false;
      continue;
    }
    eatSpace = false;
    out.writeCharCode(r);
    last = r;
  }
  return out.toString();
}
