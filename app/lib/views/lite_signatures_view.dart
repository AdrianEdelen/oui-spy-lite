import 'dart:async';

import 'package:flutter/material.dart';

import '../data/blue_modes.dart';
import '../data/signatures.dart';
import '../data/store.dart';
import '../data/watch.dart';
import '../main.dart';
import '../theme.dart';
import 'common.dart' show confirm;

/// Lean custom-signatures screen for OUI-SPY Lite.
/// Uses the binary `filters_get`/`filters_add`/`filters_del` path on LocalMesh and
/// confirmed `det clearfilters` for Clear All. Zero multi-node copy or controls.
class LiteSignaturesView extends StatefulWidget {
  const LiteSignaturesView({super.key, required this.nodeId});

  final String nodeId;

  @override
  State<LiteSignaturesView> createState() => _LiteSignaturesViewState();
}

class _LiteSignaturesViewState extends State<LiteSignaturesView> {
  static const _ruleTypes = ['OUI', 'MAC', 'NAME', 'SVC', 'CID'];

  List<Map<String, dynamic>>? _rules;
  bool _loading = false;
  bool _busy = false;
  String _type = 'OUI';
  final _idCtrl = TextEditingController();
  final _descCtrl = TextEditingController();
  String? _formErr;
  Timer? _poll;
  int _pollLeft = 0;

  bool get _online => Board.I.attached && widget.nodeId.isNotEmpty;

  @override
  void initState() {
    super.initState();
    _loadCached();
    if (_online) {
      unawaited(_refresh());
    }
  }

  @override
  void dispose() {
    _poll?.cancel();
    _idCtrl.dispose();
    _descCtrl.dispose();
    super.dispose();
  }

  List<Map<String, dynamic>>? _cachedRules() {
    final store = App.I.local?.store ?? MeshStore.I;
    final raw = store.filters[widget.nodeId] ?? store.filters[widget.nodeId.toUpperCase()];
    if (raw == null) return null;
    return [
      for (final f in raw)
        {'t': '${f['t'] ?? ''}'.toUpperCase(), 'id': '${f['id'] ?? ''}', 'd': '${f['d'] ?? ''}'},
    ];
  }

  void _loadCached() {
    final next = _cachedRules();
    if (next == null || !mounted) return;
    setState(() => _rules = next);
  }

  Future<void> _refresh() async {
    if (!_online) return;
    setState(() => _loading = true);
    try {
      await App.I.link.nodeCmd(widget.nodeId, 'filters_get');
      if (!mounted) return;
      _pollLeft = 10;
      _poll?.cancel();
      _poll = Timer.periodic(const Duration(seconds: 2), (_) {
        if (!mounted || --_pollLeft <= 0) {
          _poll?.cancel();
          return;
        }
        _loadCached();
      });
    } finally {
      if (mounted) setState(() => _loading = false);
    }
    _loadCached();
  }

  Future<void> _add() async {
    if (!_online || _busy) return;
    final (rule, err) = Rule.parse(_type, _idCtrl.text, _descCtrl.text);
    setState(() => _formErr = err);
    if (rule == null) return;
    setState(() => _busy = true);
    try {
      final res = await App.I.link.nodeCmd(widget.nodeId, 'filters_add', {
        'filters': [rule.filter],
      });
      final ok = res != null && res['ok'] != false;
      App.I.m.toast(ok ? 'Added ${sigName(rule.filter)} (confirmed)' : 'Board did not confirm rule');
      if (ok && mounted) {
        _idCtrl.clear();
        _descCtrl.clear();
        await _refresh();
      }
    } finally {
      if (mounted) setState(() => _busy = false);
    }
  }

  Future<void> _remove(Map<String, dynamic> f) async {
    if (!_online || _busy) return;
    final okConfirm = await confirm(
      context,
      'Remove signature?',
      'Remove ${sigName(f)} from the board.',
      yes: 'Remove',
      color: C.red,
    );
    if (!okConfirm || !mounted) return;
    setState(() => _busy = true);
    try {
      final res = await App.I.link.nodeCmd(widget.nodeId, 'filters_del', {
        'filters': [
          {'t': f['t'], 'id': f['id'], 'd': ''},
        ],
      });
      final ok = res != null && res['ok'] != false;
      App.I.m.toast(ok ? 'Removed signature (confirmed)' : 'Board did not confirm removal');
      if (ok) await _refresh();
    } finally {
      if (mounted) setState(() => _busy = false);
    }
  }

  Future<void> _clearAll() async {
    if (!_online || _busy) return;
    final okConfirm = await confirm(
      context,
      'Clear all custom signatures?',
      'Every signature on the board will be removed.',
      yes: 'Clear All',
      color: C.red,
    );
    if (!okConfirm || !mounted) return;
    setState(() => _busy = true);
    try {
      final res = await Board.I.detClearFiltersChecked();
      App.I.m.toast(res.ok ? 'Cleared all signatures (confirmed)' : (res.err ?? 'Board did not confirm clear'));
      if (res.ok) await _refresh();
    } finally {
      if (mounted) setState(() => _busy = false);
    }
  }

  @override
  Widget build(BuildContext context) {
    return ListenableBuilder(
      listenable: Listenable.merge([Board.I, App.I.m]),
      builder: (context, _) {
        final online = _online;
        final rules = _rules;

        return ReconPage(
          title: 'Custom Signatures',
          actions: [
            IconButton(
              tooltip: 'Refresh',
              icon: const Icon(Ph.arrowsClockwise, size: 20, color: C.soft),
              onPressed: online && !_busy && !_loading ? () => unawaited(_refresh()) : null,
            ),
          ],
          body: !online
              ? ListView(
                  padding: const EdgeInsets.all(16),
                  children: const [
                    Empty(
                      'Board offline',
                      body: 'Connect your OUI-SPY over Bluetooth or USB to view or edit custom signatures on the board.',
                      icon: Ph.plugs,
                      color: C.muted,
                    ),
                  ],
                )
              : ListView(
                  padding: const EdgeInsets.only(bottom: 32),
                  children: [
                    Group(
                      title: 'Add Signature',
                      top: 12,
                      children: [
                        Padding(
                          padding: const EdgeInsets.all(14),
                          child: Column(
                            crossAxisAlignment: CrossAxisAlignment.stretch,
                            children: [
                              Wrap(
                                spacing: 6,
                                runSpacing: 6,
                                children: [
                                  for (final t in _ruleTypes)
                                    Chip2(
                                      t,
                                      on: _type == t,
                                      off: _busy,
                                      onTap: () => setState(() {
                                        _type = t;
                                        _formErr = null;
                                      }),
                                    ),
                                ],
                              ),
                              const SizedBox(height: 10),
                              TextField(
                                controller: _idCtrl,
                                enabled: !_busy,
                                autocorrect: false,
                                decoration: InputDecoration(
                                  labelText: 'Value',
                                  hintText: idHint(_type),
                                ),
                                style: T.code,
                              ),
                              const SizedBox(height: 8),
                              TextField(
                                controller: _descCtrl,
                                enabled: !_busy,
                                decoration: const InputDecoration(
                                  labelText: 'Label (optional)',
                                  hintText: 'Short description shown on alerts',
                                ),
                              ),
                              if (_formErr != null && _formErr!.isNotEmpty) ...[
                                const SizedBox(height: 6),
                                Text(_formErr!, style: T.meta.copyWith(color: C.red)),
                              ],
                              const SizedBox(height: 10),
                              Btn(
                                _busy ? 'Working...' : 'Add to Board',
                                icon: Ph.plus,
                                kind: BtnKind.filled,
                                expand: true,
                                onTap: _busy ? null : () => unawaited(_add()),
                              ),
                            ],
                          ),
                        ),
                      ],
                    ),

                    Group(
                      title: rules == null ? 'On Board' : 'On Board (${rules.length})',
                      trailing: (rules != null && rules.isNotEmpty)
                          ? TextButton(
                              onPressed: _busy ? null : () => unawaited(_clearAll()),
                              child: const Text('Clear All', style: TextStyle(color: C.red, fontWeight: FontWeight.w600)),
                            )
                          : null,
                      children: [
                        if (_loading && rules == null)
                          const Padding(
                            padding: EdgeInsets.all(20),
                            child: Center(child: CircularProgressIndicator()),
                          )
                        else if (rules == null)
                          const Padding(
                            padding: EdgeInsets.all(16),
                            child: Text('Waiting for board signature list...', style: T.meta),
                          )
                        else if (rules.isEmpty)
                          const Padding(
                            padding: EdgeInsets.all(16),
                            child: Text('No custom signatures on the board.', style: T.meta),
                          )
                        else
                          for (final (i, f) in rules.indexed) ...[
                            if (i > 0) const Divider(indent: 16, endIndent: 16, color: C.line),
                            Padding(
                              padding: const EdgeInsets.fromLTRB(16, 10, 8, 10),
                              child: Row(
                                children: [
                                  Expanded(
                                    child: Column(
                                      crossAxisAlignment: CrossAxisAlignment.start,
                                      children: [
                                        Text(sigName(f), style: T.row.copyWith(fontSize: 14)),
                                        if ('${f['d']}'.trim().isNotEmpty) ...[
                                          const SizedBox(height: 2),
                                          Text(sigText(f), style: T.code.copyWith(fontSize: 11.5)),
                                        ],
                                      ],
                                    ),
                                  ),
                                  IconButton(
                                    tooltip: 'Remove signature',
                                    icon: const Icon(Ph.trash, size: 18, color: C.red),
                                    onPressed: _busy ? null : () => unawaited(_remove(f)),
                                  ),
                                ],
                              ),
                            ),
                          ],
                      ],
                    ),
                  ],
                ),
        );
      },
    );
  }
}
