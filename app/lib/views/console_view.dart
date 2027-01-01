// Raw console bound directly to the connected OUI-SPY board (never stopped Dashboard).
import 'dart:async';

import 'package:flutter/material.dart';

import '../data/backend.dart';
import '../data/blue_modes.dart';
import '../data/steady.dart';
import '../main.dart';
import '../theme.dart';
import 'common.dart';

const _kinds = [
  ('TLM ', C.faint),
  ('RST ', C.cyan),
  ('RFL ', C.violet),
  ('CMD ', C.amber),
  ('ACK ', C.green),
  ('OK', C.green),
  ('ERR', C.red),
  ('OTA ', C.orange),
  ('[OTA]', C.orange),
  ('[MESH]', C.sky),
  ('[HEARTBEAT]', C.silkMark),
  ('DET ', C.text),
];

Color consoleColor(ConsoleLine l) {
  if (l.src == 'phone' || l.src == 'you') return C.teal;
  final s = l.line;
  for (final (p, c) in _kinds) {
    if (s.startsWith(p)) return c;
  }
  if (s.startsWith('{')) return s.contains('"upd":1') ? C.muted : C.text;
  return C.soft;
}

const _verbs = ['status', 'tlm', 'diag', 'det', 'blescan', 'buzzvol'];

class ConsoleView extends StatefulWidget {
  const ConsoleView({super.key});
  @override
  State<ConsoleView> createState() => _ConsoleViewState();
}

class _ConsoleViewState extends State<ConsoleView> {
  final _scroll = ScrollController();
  final _send = TextEditingController();
  final _filter = TextEditingController();
  StreamSubscription<ConsoleLine>? _sub;
  Backend? _bound;
  List<ConsoleLine> _lines = [];
  final _held = <ConsoleLine>[];
  bool paused = false, stick = true;
  double _clearedAt = 0;

  @override
  void initState() {
    super.initState();
    _scroll.addListener(() {
      if (!_scroll.hasClients) return;
      final p = _scroll.position;
      final atEnd = p.pixels >= p.maxScrollExtent - 30;
      if (atEnd != stick) setState(() => stick = atEnd);
    });
    App.I.m.addListener(_onModelChange);
    Board.I.addListener(_onModelChange);
    _bind();
  }

  void _onModelChange() {
    if (!mounted) return;
    _bind();
  }

  /// Bind exclusively to App.I.board (never Dashboard).
  void _bind() {
    final b = App.I.board;
    if (identical(b, _bound)) return;
    _sub?.cancel();
    _sub = null;
    _bound = b;
    if (b == null) {
      _lines = [];
      _held.clear();
      return;
    }
    _lines = b.console.ring.where((l) => l.ts > _clearedAt).toList();
    _sub = b.console.stream.listen((l) {
      if (!mounted) return;
      if (paused) {
        _held.add(l);
        if (_held.length > 600) _held.removeRange(0, _held.length - 600);
        return;
      }
      setState(() => _add([l]));
    });
    _toEnd();
  }

  void _add(Iterable<ConsoleLine> ls) {
    _lines.addAll(ls);
    if (_lines.length > 800) _lines.removeRange(0, _lines.length - 800);
    if (stick) _toEnd();
  }

  void _toEnd() => WidgetsBinding.instance.addPostFrameCallback((_) {
    if (_scroll.hasClients) _scroll.jumpTo(_scroll.position.maxScrollExtent);
  });

  @override
  void dispose() {
    App.I.m.removeListener(_onModelChange);
    Board.I.removeListener(_onModelChange);
    _sub?.cancel();
    _scroll.dispose();
    _send.dispose();
    _filter.dispose();
    super.dispose();
  }

  Future<void> _sendLine([String? v]) async {
    final b = App.I.board;
    if (b == null || !b.connected) {
      App.I.m.toast('Board offline');
      return;
    }
    final raw = v ?? _send.text;
    if (raw.contains('\n') || raw.contains('\r') || raw.contains('\x00')) {
      App.I.m.toast('Single-line commands only');
      return;
    }
    final line = raw.trim();
    if (line.isEmpty) return;
    final ok = await b.sendLine(line);
    if (!mounted) return;
    if (ok) {
      if (v == null) _send.clear();
      setState(() => stick = true);
      _toEnd();
    } else {
      App.I.m.toast('Could not send command to board');
    }
  }

  @override
  Widget build(BuildContext context) {
    return ListenableBuilder(
      listenable: Listenable.merge([App.I.m, Board.I]),
      builder: (context, _) {
        final online = App.I.board?.connected ?? false;
        final q = _filter.text.trim().toLowerCase();
        // Filter against redacted text so masked secrets cannot be probed character by character.
        final shown = q.isEmpty
            ? _lines
            : _lines.where((l) => redactConsoleLine(l.line).toLowerCase().contains(q)).toList();

        final filter = TextField(
          controller: _filter,
          style: T.code.copyWith(color: C.text),
          onChanged: (_) => setState(() {}),
          decoration: InputDecoration(
            hintText: 'Filter lines',
            prefixIcon: const Icon(Ph.funnel, size: 16, color: C.muted),
            suffixIcon: q.isEmpty
                ? null
                : IconButton(
                    icon: const Icon(Ph.x, size: 16, color: C.muted),
                    onPressed: () => setState(_filter.clear),
                  ),
          ),
        );
        final says = Container(
          margin: const EdgeInsets.fromLTRB(16, 4, 16, 4),
          decoration: BoxDecoration(
            color: C.bg,
            borderRadius: BorderRadius.circular(3),
            border: Border.all(color: C.silkLine),
          ),
          child: Stack(
            children: [
              if (shown.isEmpty)
                Empty(
                  !online ? 'Board offline' : (q.isEmpty ? 'No lines yet' : 'No line matches'),
                  body: !online
                      ? 'Connect your OUI-SPY over Bluetooth or USB to view console output.'
                      : (q.isEmpty ? 'Console lines show here as the board prints them.' : null),
                  icon: !online ? Ph.plugs : Ph.pulse,
                )
              else
                ListView.builder(
                  controller: _scroll,
                  padding: const EdgeInsets.symmetric(horizontal: 10, vertical: 8),
                  itemCount: shown.length,
                  itemBuilder: (_, i) => _row(shown[i]),
                ),
              if (paused || !stick)
                Positioned(
                  right: 8,
                  bottom: 8,
                  child: Row(
                    children: [
                      if (paused) Tag('Paused${_held.isEmpty ? '' : ' · ${_held.length} new'}', color: C.amber),
                      if (!stick) ...[
                        const SizedBox(width: 6),
                        Material(
                          color: C.panel2,
                          shape: const CircleBorder(side: BorderSide(color: C.silkLine)),
                          child: IconButton(
                            icon: Icon(Ph.arrowDown, size: 16, color: C.accent),
                            onPressed: () {
                              setState(() => stick = true);
                              _toEnd();
                            },
                          ),
                        ),
                      ],
                    ],
                  ),
                ),
            ],
          ),
        );
        final ready = ChipRow(
          padding: const EdgeInsets.fromLTRB(16, 4, 16, 4),
          children: [
            for (final v in _verbs)
              Chip2(v, off: !online, onTap: online ? () => unawaited(_sendLine(v)) : null),
          ],
        );
        final send = SafeArea(
          top: false,
          child: Padding(
            padding: const EdgeInsets.fromLTRB(16, 4, 8, 8),
            child: Row(
              children: [
                Expanded(
                  child: TextField(
                    controller: _send,
                    enabled: online,
                    style: T.code.copyWith(color: C.text, fontSize: 13),
                    autocorrect: false,
                    enableSuggestions: false,
                    textInputAction: TextInputAction.send,
                    onSubmitted: online ? (_) => unawaited(_sendLine()) : null,
                    decoration: InputDecoration(
                      hintText: online ? 'Send command to OUI-SPY' : 'Board offline',
                    ),
                  ),
                ),
                IconButton(
                  icon: Icon(Ph.paperPlaneRight, color: online ? C.accent : C.muted),
                  onPressed: online ? () => unawaited(_sendLine()) : null,
                ),
              ],
            ),
          ),
        );
        return ReconPage(
          title: 'Console',
          actions: [
            IconButton(
              tooltip: paused ? 'Resume' : 'Pause',
              icon: Icon(paused ? Ph.play : Ph.pause, color: paused ? C.amber : C.silk),
              onPressed: () => setState(() {
                paused = !paused;
                if (!paused) {
                  _add(_held);
                  _held.clear();
                }
              }),
            ),
            IconButton(
              tooltip: 'Clear',
              icon: const Icon(Ph.trash, color: C.silk),
              onPressed: () => setState(() {
                _clearedAt = clockNow();
                _lines.clear();
                _held.clear();
              }),
            ),
          ],
          body: Column(
            children: [
              Padding(padding: const EdgeInsets.fromLTRB(16, 6, 16, 4), child: filter),
              Expanded(child: says),
              ready,
              send,
            ],
          ),
        );
      },
    );
  }

  Widget _row(ConsoleLine l) => Padding(
    padding: const EdgeInsets.symmetric(vertical: 1.5),
    child: Text.rich(
      TextSpan(
        children: [
          TextSpan(
            text: '${clock(l.ts)} ',
            style: const TextStyle(color: C.faint),
          ),
          TextSpan(
            text: redactConsoleLine(l.line),
            style: TextStyle(color: consoleColor(l)),
          ),
        ],
      ),
      style: T.code.copyWith(fontSize: 11.5, height: 1.35),
    ),
  );
}
