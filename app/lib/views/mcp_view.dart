// The MCP tab: Ask, Reports and Intel. Ask: questions in plain words about anything the app
// has seen (devices, alerts, probes, the wardriver, drones, sensors, the mesh) and the Recon,
// answered by the model set up in Settings > MCP within the grants; each tool it runs shows
// inline, its full result a tap away. Reports and Intel: mcp_panes.dart.
import 'dart:convert';

import 'package:flutter/material.dart';

import '../data/car_screen.dart' show CarScreen;
import '../data/mcp_chat.dart';
import '../data/mcp_grants.dart';
import '../data/mcp_settings.dart';
import '../main.dart';
import '../theme.dart';
import 'mcp_panes.dart';
import 'mcp_settings_view.dart';

/// Questions to start from, on the empty page.
const mcpStarters = [
  'What new devices turned up today?',
  'Any drones in the last few hours?',
  'Which networks do the phones around ask for?',
  'What is the Recon doing right now?',
];

class McpView extends StatefulWidget {
  const McpView({super.key});
  @override
  State<McpView> createState() => _McpViewState();
}

class _McpViewState extends State<McpView> with SingleTickerProviderStateMixin {
  final input = TextEditingController();
  final scroll = ScrollController();
  late final AnimationController pulse;
  final open = <ToolItem>{}; // tool rows opened to their full result
  McpChat get chat => McpChat.I;
  int _seen = 0;

  /// Ask, Reports or Intel.
  int pane = 0;

  @override
  void initState() {
    super.initState();
    pulse = AnimationController(vsync: this, duration: const Duration(milliseconds: 1100));
    chat.addListener(_changed);
    _seen = chat.items.length;
    if (chat.busy) pulse.repeat(reverse: true);
    WidgetsBinding.instance.addPostFrameCallback((_) => _toEnd(jump: true));
  }

  @override
  void dispose() {
    chat.removeListener(_changed);
    pulse.dispose();
    input.dispose();
    scroll.dispose();
    super.dispose();
  }

  void _changed() {
    if (chat.busy && !pulse.isAnimating) {
      pulse.repeat(reverse: true);
    } else if (!chat.busy && pulse.isAnimating) {
      pulse.stop();
    }
    if (chat.items.length < _seen) open.clear(); // cleared
    if (chat.items.length != _seen || chat.busy) {
      final grew = chat.items.length > _seen;
      _seen = chat.items.length;
      // follows the conversation, unless the person scrolled up to read (their own question
      // always comes into view)
      final p = scroll.hasClients ? scroll.position : null;
      final reading = p != null && p.maxScrollExtent - p.pixels > 160;
      if (!reading || (grew && chat.items.last is AskItem)) _toEnd();
    }
  }

  /// The newest row in view.
  void _toEnd({bool jump = false}) => WidgetsBinding.instance.addPostFrameCallback((_) {
    if (!mounted || !scroll.hasClients) return;
    final end = scroll.position.maxScrollExtent;
    if (jump) {
      scroll.jumpTo(end);
    } else {
      scroll.animateTo(end, duration: const Duration(milliseconds: 260), curve: Curves.easeOut);
    }
  });

  void _send([String? text]) {
    final q = (text ?? input.text).trim();
    if (q.isEmpty || chat.busy) return;
    input.clear();
    chat.ask(q);
  }

  /// What the model may read (a tap: Settings > MCP), and whether the Recon is linked.
  Widget _grants() => ListenableBuilder(
    listenable: Listenable.merge([McpAccess.I, App.I.m]),
    builder: (context, _) {
      final a = McpAccess.I;
      final n = mcpGrants.where((g) => a.granted(g.key)).length;
      final linked = reconLinked();
      return InkWell(
        onTap: () => Navigator.of(context).push(MaterialPageRoute(builder: (_) => const McpSettingsView())),
        child: Padding(
          padding: const EdgeInsets.fromLTRB(18, 0, 16, 8),
          child: Row(
            children: [
              Icon(Ph.lockKey, size: 13, color: n > 0 ? C.violet : C.silk),
              const SizedBox(width: 6),
              Expanded(
                child: Text.rich(
                  TextSpan(
                    children: [
                      TextSpan(text: '$n of ${mcpGrants.length} granted', style: TextStyle(color: n > 0 ? C.purple : C.muted)),
                      const TextSpan(text: '  ·  '),
                      TextSpan(text: a.loc ? 'positions shared' : 'positions off', style: TextStyle(color: a.loc ? C.amber : C.muted)),
                      const TextSpan(text: '  ·  '),
                      TextSpan(text: linked ? 'Recon linked' : 'no Recon', style: TextStyle(color: linked ? C.green : C.muted)),
                    ],
                  ),
                  maxLines: 1,
                  overflow: TextOverflow.ellipsis,
                  style: T.meta.copyWith(fontSize: 11.5),
                ),
              ),
              const Icon(Ph.caretRight, size: 13, color: C.silkMark),
            ],
          ),
        ),
      );
    },
  );

  @override
  Widget build(BuildContext context) {
    final pick = Seg<int>(items: const [(0, 'Ask'), (1, 'Reports'), (2, 'Intel')], value: pane, color: C.violet, onChanged: (v) => setState(() => pane = v));
    final said = ListenableBuilder(
      listenable: chat,
      builder: (context, _) => chat.items.isEmpty ? _empty() : _list(),
    );
    // a car's low, wide screen: what answers, what it may read and the keys beside what was said
    if (CarSplit.of(context)) {
      final side = [pick, _who()];
      return switch (pane) {
        1 => McpReportsPane(lead: side),
        2 => McpIntelPane(lead: side),
        _ => CarSplit(
          side: [
            ...side,
            ListenableBuilder(
              listenable: chat,
              builder: (context, _) => chat.items.isEmpty ? const SizedBox.shrink() : Btn('Clear', icon: Ph.broom, kind: BtnKind.ghost, color: C.text, expand: true, onTap: chat.clear),
            ),
          ],
          child: Column(children: [Expanded(child: said), CarFoot(child: _composer())]),
        ),
      };
    }
    return Column(
      children: [
        _head(),
        _grants(),
        Padding(padding: const EdgeInsets.fromLTRB(16, 0, 16, 6), child: pick),
        Expanded(
          child: switch (pane) {
            1 => const McpReportsPane(),
            2 => const McpIntelPane(),
            _ => said,
          },
        ),
        if (pane == 0) _composer(),
      ],
    );
  }

  /// [_head] and [_grants] in a car's column, on lines of their own (a touch: Settings > MCP).
  Widget _who() => ListenableBuilder(
    listenable: Listenable.merge([McpSettings.I, McpAccess.I, App.I.m]),
    builder: (context, _) {
      final a = McpAccess.I;
      final n = mcpGrants.where((g) => a.granted(g.key)).length;
      final linked = reconLinked();
      Widget line(String s, Color c) => Padding(padding: const EdgeInsets.only(top: 3), child: Text(s, style: T.meta.copyWith(fontSize: 12.5, color: c)));
      return Panel(
        padding: const EdgeInsets.fromLTRB(10, 9, 8, 10),
        onTap: () => Navigator.of(context).push(MaterialPageRoute(builder: (_) => const McpSettingsView())),
        child: Row(
          children: [
            Expanded(
              child: Column(
                crossAxisAlignment: CrossAxisAlignment.start,
                children: [
                  Text(McpSettings.I.summary.toUpperCase(), style: T.silk.copyWith(color: C.soft)),
                  line('$n of ${mcpGrants.length} granted', n > 0 ? C.purple : C.muted),
                  line(a.loc ? 'Positions shared' : 'Positions off', a.loc ? C.amber : C.muted),
                  line(linked ? 'Recon linked' : 'No Recon', linked ? C.green : C.muted),
                ],
              ),
            ),
            const Icon(Ph.caretRight, size: 14, color: C.silkMark),
          ],
        ),
      );
    },
  );

  // ------------------------------------------------------------------ the head

  Widget _head() => ListenableBuilder(
    listenable: Listenable.merge([chat, McpSettings.I, McpAccess.I, App.I.m]),
    builder: (context, _) {
      final linked = reconLinked();
      final s = McpSettings.I;
      return Padding(
        padding: const EdgeInsets.fromLTRB(18, 4, 8, 2),
        child: SizedBox(
          height: 36,
          child: Row(
            children: [
              const Icon(Ph.sparkle, size: 15, color: C.silk),
              const SizedBox(width: 7),
              Text('MCP', style: T.label),
              const SizedBox(width: 10),
              Expanded(child: Container(height: 1, color: C.silkLine)),
              const SizedBox(width: 10),
              Dot(linked ? C.green : C.violet, size: 7),
              const SizedBox(width: 7),
              ConstrainedBox(
                constraints: BoxConstraints(maxWidth: MediaQuery.sizeOf(context).width * 0.55),
                child: Text(
                  s.summary.toUpperCase(),
                  maxLines: 1,
                  overflow: TextOverflow.ellipsis,
                  style: const TextStyle(fontFamily: mono, fontSize: 10, fontWeight: FontWeight.w600, letterSpacing: 1, color: C.soft),
                ),
              ),
              if (pane == 0 && chat.items.isNotEmpty) ...[
                const SizedBox(width: 2),
                IconButton(
                  tooltip: 'Clear the conversation',
                  visualDensity: VisualDensity.compact,
                  icon: const Icon(Ph.broom, size: 18, color: C.silk),
                  onPressed: chat.clear,
                ),
              ] else
                const SizedBox(width: 10),
            ],
          ),
        ),
      );
    },
  );

  // ------------------------------------------------------------------ empty

  Widget _empty() {
    final s = McpSettings.I;
    final cloud = s.provider.cloud;
    return ListView(
      padding: const EdgeInsets.fromLTRB(24, 22, 24, 16),
      children: [
        Center(child: IconTile(Ph.sparkle, C.violet, size: 58)),
        const SizedBox(height: 16),
        Text('Ask about anything seen', textAlign: TextAlign.center, style: T.h2.copyWith(fontSize: 17)),
        const SizedBox(height: 6),
        Text(
          "A model answers from the app's data and the Recon over MCP, within what you granted: devices, alerts, probes, the "
          'wardriver, drones, sensors, the mesh. Every tool it runs shows here.',
          textAlign: TextAlign.center,
          style: T.meta.copyWith(fontSize: 13.5, height: 1.45),
        ),
        const SizedBox(height: 20),
        for (final q in mcpStarters) _Starter(q, onTap: () => _send(q)),
        const SizedBox(height: 14),
        Row(
          mainAxisAlignment: MainAxisAlignment.center,
          children: [
            Icon(cloud ? Ph.cloud : Ph.houseLine, size: 13, color: cloud ? C.amber : C.green),
            const SizedBox(width: 6),
            Flexible(
              child: Text(
                cloud ? '${s.provider.company} receives what the model reads within the grants' : 'Ollama on your network: nothing leaves it',
                textAlign: TextAlign.center,
                style: T.meta.copyWith(fontSize: 11.5, color: cloud ? C.amber : C.green),
              ),
            ),
          ],
        ),
      ],
    );
  }

  // ------------------------------------------------------------------ the conversation

  Widget _list() {
    final items = chat.items;
    return ListView.builder(
      controller: scroll,
      padding: const EdgeInsets.fromLTRB(14, 4, 14, 14),
      itemCount: items.length + (chat.busy ? 1 : 0),
      itemBuilder: (context, i) {
        if (i == items.length) return _Working(pulse: pulse, status: chat.status, who: McpSettings.I.model);
        return switch (items[i]) {
          final AskItem a => _Ask(a.text),
          final ReplyItem r => _Reply(r.text, r.who),
          final ToolItem t => _ToolRow(
            t,
            open: open.contains(t),
            onTap: () => setState(() => open.contains(t) ? open.remove(t) : open.add(t)),
          ),
          final NoteItem n => _Note(n.text, error: n.error),
        };
      },
    );
  }

  // ------------------------------------------------------------------ asking

  Widget _composer() => ListenableBuilder(
    listenable: Listenable.merge([chat, input, App.I.m]),
    builder: (context, _) {
      final linked = chat.linked();
      final busy = chat.busy;
      final can = !busy && input.text.trim().isNotEmpty;
      return Container(
        decoration: const BoxDecoration(
          color: C.bg,
          border: Border(top: BorderSide(color: C.silkLine)),
        ),
        padding: const EdgeInsets.fromLTRB(12, 8, 10, 8),
        child: Row(
          crossAxisAlignment: CrossAxisAlignment.end,
          children: [
            Expanded(
              child: TextField(
                controller: input,
                minLines: 1,
                maxLines: 4,
                textInputAction: TextInputAction.send,
                textCapitalization: TextCapitalization.sentences,
                onSubmitted: (_) => _send(),
                style: T.row.copyWith(fontSize: 14.5, fontWeight: FontWeight.w400),
                decoration: InputDecoration(
                  hintText: linked ? 'Ask about anything, or the Recon' : 'Ask about anything the app has seen',
                  contentPadding: const EdgeInsets.symmetric(horizontal: 14, vertical: 12),
                ),
              ),
            ),
            const SizedBox(width: 8),
            if (busy)
              _RoundAction(icon: PhF.stop, color: C.red, filled: false, tooltip: 'Stop', onTap: chat.stop)
            else
              _RoundAction(icon: PhF.paperPlaneRight, color: C.accent, filled: true, tooltip: 'Send', onTap: can ? _send : null),
          ],
        ),
      );
    },
  );
}

/// The send (or stop) button: a lit disc.
class _RoundAction extends StatelessWidget {
  const _RoundAction({required this.icon, required this.color, required this.filled, required this.tooltip, this.onTap});
  final IconData icon;
  final Color color;
  final bool filled;
  final String tooltip;
  final VoidCallback? onTap;
  @override
  Widget build(BuildContext context) {
    final on = onTap != null;
    final c = on ? color : color.withValues(alpha: 0.4); // nothing to send yet: the same light, dimmed
    return Tooltip(
      message: tooltip,
      child: Container(
        width: 46,
        height: 46,
        decoration: BoxDecoration(
          shape: BoxShape.circle,
          color: filled && on ? c : C.bg,
          border: Border.all(color: filled && on ? c : c.withValues(alpha: 0.7), width: 1.4),
        ),
        child: Material(
          type: MaterialType.transparency,
          shape: const CircleBorder(),
          clipBehavior: Clip.antiAlias,
          child: InkWell(
            onTap: onTap,
            child: Icon(icon, size: 19, color: filled && on ? C.bg : c),
          ),
        ),
      ),
    );
  }
}

/// A question to start from.
class _Starter extends StatelessWidget {
  const _Starter(this.text, {required this.onTap});
  final String text;
  final VoidCallback onTap;
  @override
  Widget build(BuildContext context) => Padding(
    padding: const EdgeInsets.only(bottom: 8),
    child: Material(
      color: C.bg.withValues(alpha: 0.72),
      shape: RoundedRectangleBorder(borderRadius: BorderRadius.circular(3), side: const BorderSide(color: C.silkLine)),
      clipBehavior: Clip.antiAlias,
      child: InkWell(
        onTap: onTap,
        child: Padding(
          padding: const EdgeInsets.fromLTRB(14, 11, 12, 11),
          child: Row(
            children: [
              Expanded(child: Text(text, style: T.body.copyWith(fontSize: 13.5, color: C.soft))),
              const SizedBox(width: 8),
              Icon(Ph.arrowUpRight, size: 15, color: C.accent),
            ],
          ),
        ),
      ),
    ),
  );
}

/// The person's question: on the right, in the accent.
class _Ask extends StatelessWidget {
  const _Ask(this.text);
  final String text;
  @override
  Widget build(BuildContext context) => Padding(
    padding: const EdgeInsets.fromLTRB(44, 12, 0, 4),
    child: Column(
      crossAxisAlignment: CrossAxisAlignment.end,
      children: [
        Text('YOU', style: T.silk.copyWith(fontSize: 9.5, letterSpacing: 1.4)),
        const SizedBox(height: 4),
        Container(
          padding: const EdgeInsets.fromLTRB(13, 9, 13, 10),
          decoration: BoxDecoration(
            color: C.accent.withValues(alpha: 0.08),
            borderRadius: BorderRadius.circular(3),
            border: Border.all(color: C.accent.withValues(alpha: 0.55)),
          ),
          child: SelectableText(text, style: T.body.copyWith(color: C.text, fontSize: 14.5)),
        ),
      ],
    ),
  );
}

/// The model's words: a violet trace down the left, its name over them.
class _Reply extends StatelessWidget {
  const _Reply(this.text, this.who);
  final String text, who;
  @override
  Widget build(BuildContext context) => Padding(
    padding: const EdgeInsets.fromLTRB(0, 10, 12, 4),
    child: Container(
      padding: const EdgeInsets.only(left: 12),
      decoration: const BoxDecoration(
        border: Border(left: BorderSide(color: C.violet, width: 2)),
      ),
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.start,
        children: [
          Row(
            children: [
              const Icon(PhF.sparkle, size: 12, color: C.violet),
              const SizedBox(width: 6),
              Flexible(
                child: Text(
                  who.toUpperCase(),
                  maxLines: 1,
                  overflow: TextOverflow.ellipsis,
                  style: const TextStyle(fontFamily: mono, fontSize: 9.5, fontWeight: FontWeight.w600, letterSpacing: 1.3, color: C.violet),
                ),
              ),
            ],
          ),
          const SizedBox(height: 5),
          SelectableText.rich(richText(text), style: T.body.copyWith(color: C.text, fontSize: 14.5, height: 1.45)),
        ],
      ),
    ),
  );
}

/// The model's text with its **bold** and `code` drawn as such.
TextSpan richText(String s) {
  final spans = <InlineSpan>[];
  var at = 0;
  for (final m in RegExp(r'\*\*(.+?)\*\*|`([^`\n]+)`').allMatches(s)) {
    if (m.start > at) spans.add(TextSpan(text: s.substring(at, m.start)));
    spans.add(
      m[1] != null
          ? TextSpan(
              text: m[1],
              style: const TextStyle(fontWeight: FontWeight.w600, color: C.text),
            )
          : TextSpan(
              text: m[2],
              style: const TextStyle(fontFamily: mono, fontSize: 13, color: C.cyan),
            ),
    );
    at = m.end;
  }
  if (at < s.length) spans.add(TextSpan(text: s.substring(at)));
  return TextSpan(children: spans);
}

/// A tool the model ran: its name and arguments, how it went, the first of what it printed;
/// tapped, all of it.
class _ToolRow extends StatelessWidget {
  const _ToolRow(this.t, {required this.open, required this.onTap});
  final ToolItem t;
  final bool open;
  final VoidCallback onTap;

  /// The arguments in a few words: a command as it is typed, anything else as key=value.
  static String argsLine(ToolItem t) {
    final cmd = t.args['command'];
    if (t.name == 'recon_command' && cmd is String) return cmd;
    return t.args.entries.map((e) => '${e.key}=${e.value is String ? e.value : jsonEncode(e.value)}').join('  ');
  }

  /// The first lines worth reading (not the section marks recon_status prints).
  static String gist(String result) {
    final lines = [
      for (final l in result.split('\n'))
        if (l.trim().isNotEmpty && !l.trimLeft().startsWith('##')) l.trim(),
    ];
    return lines.take(2).join('\n');
  }

  @override
  Widget build(BuildContext context) {
    final c = !t.done ? C.amber : (t.error ? C.red : C.green);
    final args = argsLine(t), car = CarScreen.I.on;
    final g = gist(t.result);
    final lines = '\n'.allMatches(t.result.trim()).length + 1;
    return Panel(
      margin: const EdgeInsets.fromLTRB(14, 5, 0, 5),
      padding: const EdgeInsets.fromLTRB(12, 10, 10, 10),
      edge: c,
      onTap: t.done ? onTap : null,
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.stretch,
        children: [
          Row(
            children: [
              Icon(Ph.terminal, size: 15, color: c),
              const SizedBox(width: 8),
              if (car)
                Expanded(child: Text(t.name, style: const TextStyle(fontFamily: mono, fontSize: 12.5, fontWeight: FontWeight.w600, color: C.text)))
              else ...[
                Text(t.name, style: const TextStyle(fontFamily: mono, fontSize: 12.5, fontWeight: FontWeight.w600, color: C.text)),
                const SizedBox(width: 8),
                Expanded(
                  child: Text(
                    args,
                    maxLines: 1,
                    overflow: TextOverflow.ellipsis,
                    style: const TextStyle(fontFamily: mono, fontSize: 12, color: C.cyan),
                  ),
                ),
              ],
              const SizedBox(width: 6),
              if (!t.done)
                const SizedBox(width: 13, height: 13, child: CircularProgressIndicator(strokeWidth: 1.6, color: C.amber))
              else ...[
                Tag(t.error ? 'Error' : 'OK', color: c),
                const SizedBox(width: 4),
                Icon(open ? Ph.caretUp : Ph.caretDown, size: 13, color: C.silkMark),
              ],
            ],
          ),
          // (on a car's screen: under its name, all of them)
          if (car && args.isNotEmpty && !open) ...[
            const SizedBox(height: 5),
            Text(args, style: const TextStyle(fontFamily: mono, fontSize: 12, color: C.cyan)),
          ],
          if (t.done && !open && g.isNotEmpty) ...[
            const SizedBox(height: 6),
            Text(g, maxLines: car ? 6 : 2, overflow: TextOverflow.ellipsis, style: T.code.copyWith(fontSize: 11.5, color: C.soft, height: 1.35)),
            if (lines > 2) ...[
              const SizedBox(height: 3),
              Text('$lines LINES · TAP FOR ALL', style: T.silk.copyWith(fontSize: 8.5, letterSpacing: 1)),
            ],
          ],
          if (open) ...[
            if (t.args.isNotEmpty) ...[
              const SizedBox(height: 10),
              Text('ARGUMENTS', style: T.silk.copyWith(fontSize: 9)),
              const SizedBox(height: 4),
              _Code(const JsonEncoder.withIndent('  ').convert(t.args)),
            ],
            const SizedBox(height: 10),
            Text('WHAT IT PRINTED', style: T.silk.copyWith(fontSize: 9)),
            const SizedBox(height: 4),
            _Code(t.result.trim().isEmpty ? '(nothing)' : t.result.trim(), maxHeight: 320),
          ],
        ],
      ),
    );
  }
}

class _Code extends StatelessWidget {
  const _Code(this.text, {this.maxHeight = 160});
  final String text;
  final double maxHeight;
  @override
  Widget build(BuildContext context) => Container(
    width: double.infinity,
    padding: const EdgeInsets.all(10),
    decoration: BoxDecoration(
      color: C.panel,
      borderRadius: BorderRadius.circular(3),
      border: Border.all(color: C.line2),
    ),
    child: ConstrainedBox(
      constraints: BoxConstraints(maxHeight: maxHeight),
      child: SingleChildScrollView(
        child: SelectableText(text, style: T.code.copyWith(fontSize: 11.5, color: C.soft, height: 1.4)),
      ),
    ),
  );
}

/// A note from the app: why it stopped, or what went wrong.
class _Note extends StatelessWidget {
  const _Note(this.text, {this.error = false});
  final String text;
  final bool error;
  @override
  Widget build(BuildContext context) {
    final c = error ? C.red : C.amber;
    return Padding(
      padding: const EdgeInsets.fromLTRB(8, 10, 8, 6),
      child: Row(
        mainAxisAlignment: MainAxisAlignment.center,
        crossAxisAlignment: CrossAxisAlignment.start,
        children: [
          Padding(
            padding: const EdgeInsets.only(top: 1),
            child: Icon(error ? Ph.warningCircle : Ph.info, size: 14, color: c),
          ),
          const SizedBox(width: 7),
          Flexible(child: Text(text, style: T.meta.copyWith(color: c, height: 1.4))),
        ],
      ),
    );
  }
}

/// While the model thinks or a tool runs: a pulsing light and what is going on.
class _Working extends StatelessWidget {
  const _Working({required this.pulse, required this.status, required this.who});
  final Animation<double> pulse;
  final String status, who;
  @override
  Widget build(BuildContext context) => Padding(
    padding: const EdgeInsets.fromLTRB(2, 12, 0, 4),
    child: Row(
      children: [
        AnimatedBuilder(
          animation: pulse,
          builder: (_, _) => Dot(C.violet.withValues(alpha: 0.35 + 0.65 * pulse.value), size: 7),
        ),
        const SizedBox(width: 9),
        Flexible(
          child: Text(
            [if (status.isNotEmpty) status, if (who.isNotEmpty) who].join(' · ').toUpperCase(),
            maxLines: CarList.of(context) ? null : 1,
            overflow: CarList.of(context) ? null : TextOverflow.ellipsis,
            style: const TextStyle(fontFamily: mono, fontSize: 10, fontWeight: FontWeight.w600, letterSpacing: 1.2, color: C.purple),
          ),
        ),
      ],
    ),
  );
}
