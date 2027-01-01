import 'dart:async';

import 'package:flutter/material.dart';
import 'package:flutter/services.dart';

import '../data/alert_catalog_gen.dart';
import '../data/blue_modes.dart';
import '../data/board_doctor.dart';
import '../data/exp_flags.dart';
import '../main.dart';
import '../theme.dart';

/// In-app OUI-SPY Doctor screen: runs read-only diagnostics on open plus explicit
/// user-triggered buzzer/LED hardware self-tests.
class DoctorView extends StatefulWidget {
  const DoctorView({super.key});

  @override
  State<DoctorView> createState() => _DoctorViewState();
}

class _DoctorViewState extends State<DoctorView> {
  DoctorReport? _report;
  bool _running = false;
  String _step = 'Ready';
  double _progress = 0;
  bool _rawOpen = false;
  bool _cycling = false;
  Timer? _cycleTimer;
  int _cycleIdx = 0;
  List<String> _cycleIds = _cycleOrder;

  static const _cycleOrder = ['flock', 'police', 'glasses', 'tracker', 'drone', 'follow', 'hit'];

  @override
  void initState() {
    super.initState();
    unawaited(_run());
  }

  @override
  void dispose() {
    _cycleTimer?.cancel();
    super.dispose();
  }

  Future<void> _run() async {
    if (_running) return;
    setState(() {
      _running = true;
      _step = 'Starting...';
      _progress = 0.05;
    });
    final doctor = BoardDoctor.fromLive(settings: App.I.s);
    final rep = await doctor.run(
      onProgress: (step, p) {
        if (!mounted) return;
        setState(() {
          _step = step;
          _progress = p;
        });
      },
    );
    if (!mounted) return;
    setState(() {
      _report = rep;
      _running = false;
    });
  }

  Future<void> _copyReport() async {
    final rep = _report;
    if (rep == null) return;
    await Clipboard.setData(ClipboardData(text: rep.toPlainText()));
    App.I.m.toast('Copied Doctor report');
  }

  Future<void> _testPip() async {
    final b = Board.I;
    if (!b.attached || !b.hasLiteFw) return;
    final vol = b.buzzVol;
    if (vol == null) {
      App.I.m.toast('Waiting for board volume report...');
      return;
    }
    if (b.buzzerOn == false || vol == 0) {
      App.I.m.toast(b.buzzerOn == false ? 'Board buzzer is muted — unmute to hear the pip' : 'Board buzzer volume is 0%');
    }
    final res = await b.setBuzzVol(vol, pip: true);
    App.I.m.toast(res.ok ? 'Buzzer test pip confirmed' : 'Board did not confirm pip: ${res.error}');
  }

  void _toggleCycle() {
    if (_cycling) {
      _cycleTimer?.cancel();
      _cycleTimer = null;
      setState(() => _cycling = false);
      return;
    }
    final b = Board.I;
    if (!b.attached || !b.hasLiteFw) return;
    List<String> ids = _cycleOrder;
    if (ExpFlags.customAlertTones && b.buzzCats != null && b.buzzCats!.isNotEmpty) {
      final sorted = List<BoardBuzzCat>.from(b.buzzCats!)
        ..sort((a, z) {
          final oa = alertCategoryById(a.id)?.uiOrder ?? 1000 + a.bit;
          final oz = alertCategoryById(z.id)?.uiOrder ?? 1000 + z.bit;
          final cmp = oa.compareTo(oz);
          return cmp != 0 ? cmp : a.bit.compareTo(z.bit);
        });
      ids = sorted.map((c) => c.id).toList();
    }
    if (ids.isEmpty) return;
    setState(() {
      _cycling = true;
      _cycleIdx = 0;
      _cycleIds = ids;
    });
    unawaited(b.testBoardBeep(_cycleIds[0]));
    _cycleTimer = Timer.periodic(const Duration(milliseconds: 1100), (t) {
      _cycleIdx++;
      if (!mounted || !Board.I.attached || _cycleIdx >= _cycleIds.length) {
        t.cancel();
        if (mounted) {
          setState(() {
            _cycling = false;
            _cycleTimer = null;
          });
        }
        return;
      }
      unawaited(Board.I.testBoardBeep(_cycleIds[_cycleIdx]));
    });
  }

  Future<void> _blinkLed() async {
    final b = Board.I;
    if (!b.attached) return;
    final prevLed = b.ledOn;
    final buz = b.buzzerOn;
    if (prevLed == null || buz == null) {
      App.I.m.toast('Waiting for board audio/LED state...');
      return;
    }
    final res1 = await b.setAudio(buzzer: buz, led: !prevLed);
    if (!res1.ok) {
      App.I.m.toast('Board did not confirm LED blink: ${res1.error}');
      return;
    }
    try {
      await Future<void>.delayed(const Duration(milliseconds: 650));
    } finally {
      if (b.attached) {
        final res2 = await b.setAudio(buzzer: buz, led: prevLed);
        if (mounted) {
          App.I.m.toast(res2.ok ? 'LED blink confirmed' : 'Board did not confirm LED restore: ${res2.error}');
        }
      }
    }
  }

  Color _statusColor(DoctorStatus s) => switch (s) {
    DoctorStatus.pass => C.green,
    DoctorStatus.warn => C.amber,
    DoctorStatus.fail => C.red,
    DoctorStatus.skip => C.muted,
  };

  IconData _statusIcon(DoctorStatus s) => switch (s) {
    DoctorStatus.pass => Ph.checkCircle,
    DoctorStatus.warn => Ph.warning,
    DoctorStatus.fail => Ph.xCircle,
    DoctorStatus.skip => Ph.minusCircle,
  };

  @override
  Widget build(BuildContext context) {
    return ListenableBuilder(
      listenable: Listenable.merge([Board.I, App.I.s]),
      builder: (context, _) {
        final b = Board.I;
        final rep = _report;
        final snap = rep?.snapshot;

        return ReconPage(
          title: 'OUI-SPY Doctor',
          actions: [
            if (rep != null)
              IconButton(
                tooltip: 'Copy report',
                icon: const Icon(Ph.copy, size: 20, color: C.soft),
                onPressed: _copyReport,
              ),
          ],
          body: ListView(
            padding: const EdgeInsets.only(bottom: 32),
            children: [
              Panel(
                margin: const EdgeInsets.fromLTRB(16, 12, 16, 4),
                child: Column(
                  crossAxisAlignment: CrossAxisAlignment.stretch,
                  children: [
                    Row(
                      children: [
                        Expanded(
                          child: Text(
                            _running ? 'Checking board...' : (rep?.overallLabel ?? 'Ready'),
                            style: const TextStyle(fontFamily: sans, color: C.text, fontSize: 16, fontWeight: FontWeight.w600),
                          ),
                        ),
                        if (rep != null) ...[
                          Tag('${rep.passCount} pass', color: C.green),
                          const SizedBox(width: 4),
                          if (rep.warnCount > 0) ...[Tag('${rep.warnCount} warn', color: C.amber), const SizedBox(width: 4)],
                          if (rep.failCount > 0) Tag('${rep.failCount} fail', color: C.red),
                        ],
                      ],
                    ),
                    const SizedBox(height: 6),
                    Text(_running ? _step : 'Read-only check of link, firmware, memory, stability, RF intake, buzzer & GPS.', style: T.meta),
                    if (_running) ...[
                      const SizedBox(height: 10),
                      LinearProgressIndicator(value: _progress, color: C.accent, backgroundColor: C.line),
                    ],
                    const SizedBox(height: 12),
                    Row(
                      children: [
                        Expanded(
                          child: Btn(
                            _running ? 'Running...' : 'Run Again',
                            icon: Ph.arrowsClockwise,
                            kind: BtnKind.filled,
                            onTap: _running ? null : _run,
                          ),
                        ),
                        const SizedBox(width: 8),
                        Expanded(
                          child: Btn(
                            'Copy Report',
                            icon: Ph.copy,
                            kind: BtnKind.tonal,
                            color: C.soft,
                            onTap: rep == null ? null : _copyReport,
                          ),
                        ),
                      ],
                    ),
                  ],
                ),
              ),

              Group(
                title: 'Hardware Self-Test',
                children: [
                  Padding(
                    padding: const EdgeInsets.all(14),
                    child: Column(
                      crossAxisAlignment: CrossAxisAlignment.stretch,
                      children: [
                        Row(
                          children: [
                            Expanded(
                              child: Btn(
                                'Test Pip',
                                icon: Ph.speakerHigh,
                                onTap: (b.attached && b.hasLiteFw) ? _testPip : null,
                              ),
                            ),
                            const SizedBox(width: 8),
                            Expanded(
                              child: Btn(
                                _cycling ? 'Stop Beeps' : 'Cycle All 7 Beeps',
                                icon: _cycling ? Ph.stop : Ph.waveform,
                                color: _cycling ? C.red : C.accent,
                                onTap: (b.attached && b.hasLiteFw) ? _toggleCycle : null,
                              ),
                            ),
                          ],
                        ),
                        const SizedBox(height: 8),
                        Row(
                          children: [
                            Expanded(
                              child: Btn(
                                'Blink LED',
                                icon: Ph.lightbulb,
                                onTap: b.attached ? _blinkLed : null,
                              ),
                            ),
                          ],
                        ),
                        if (!b.attached)
                          const Padding(
                            padding: EdgeInsets.only(top: 8),
                            child: Text('Connect a board to run buzzer and LED self-tests.', style: T.meta),
                          )
                        else if (!b.hasLiteFw)
                          const Padding(
                            padding: EdgeInsets.only(top: 8),
                            child: Text('Install OUI-SPY Lite firmware to unlock piezo buzzer tests.', style: T.meta),
                          ),
                      ],
                    ),
                  ),
                ],
              ),

              if (snap != null && (snap.hasTlm || snap.hasDiag))
                Group(
                  title: 'Live Board Data',
                  children: [
                    Padding(
                      padding: const EdgeInsets.symmetric(horizontal: 16, vertical: 10),
                      child: Column(
                        children: [
                          _kv('Node ID', snap.nodeId.isEmpty ? '-' : snap.nodeId),
                          _kv('Firmware', '${snap.kind.isEmpty ? '-' : snap.kind}${snap.fw.isEmpty ? '' : ' · ${snap.fw}'}'),
                          if (snap.chipRev != null || snap.cores != null || snap.flashMb != null)
                            _kv('Hardware', 'ESP32-S3 rev ${snap.chipRev ?? '?'} · ${snap.cores ?? '?'}c ${snap.mhz ?? '?'} MHz · ${snap.flashMb ?? '?'} MB'),
                          if (snap.part.isNotEmpty) _kv('Partition', '${snap.part}${snap.otaPending == true ? ' (verify pending)' : ''}'),
                          if (snap.uptimeS != null) _kv('Uptime', formatUptime(snap.uptimeS!)),
                          if (snap.resetReason != null) _kv('Last Reset', resetReasonLabel(snap.resetReason!)),
                          if (snap.heapFree != null)
                            _kv('Heap', '${formatBytes(snap.heapFree!)}${snap.heapMin != null ? ' (min ${formatBytes(snap.heapMin!)})' : ''}'),
                          if (snap.nvsFree != null) _kv('NVS Free', '${snap.nvsFree}${snap.nvsTotal != null ? ' / ${snap.nvsTotal}' : ''}'),
                          if (snap.batPct != null || snap.batMv != null)
                            _kv('Battery', '${snap.batPct ?? '?'}%${snap.batMv != null ? ' (${snap.batMv} mV)' : ''}${snap.batCharging == true ? ' · charging' : ''}'),
                          _kv('Mode / Filters', '${snap.mode.isEmpty ? '-' : snap.mode} · ${snap.filters ?? '?'} filters'),
                          if (snap.wdWifiDelta != null || snap.wdBleDelta != null)
                            _kv('RF Sample Δ', 'Wi-Fi +${snap.wdWifiDelta ?? '-'} · BLE +${snap.wdBleDelta ?? '-'}'),
                        ],
                      ),
                    ),
                  ],
                ),

              if (rep != null)
                Group(
                  title: 'Checks (${rep.checks.length})',
                  children: [
                    for (final c in rep.checks)
                      Padding(
                        padding: const EdgeInsets.fromLTRB(16, 10, 16, 10),
                        child: Row(
                          crossAxisAlignment: CrossAxisAlignment.start,
                          children: [
                            Padding(
                              padding: const EdgeInsets.only(top: 1),
                              child: Icon(_statusIcon(c.status), size: 18, color: _statusColor(c.status)),
                            ),
                            const SizedBox(width: 10),
                            Expanded(
                              child: Column(
                                crossAxisAlignment: CrossAxisAlignment.start,
                                children: [
                                  Row(
                                    children: [
                                      Expanded(
                                        child: Text(
                                          c.title,
                                          style: const TextStyle(fontFamily: sans, color: C.text, fontSize: 14, fontWeight: FontWeight.w500),
                                        ),
                                      ),
                                      Tag(c.status.name.toUpperCase(), color: _statusColor(c.status)),
                                    ],
                                  ),
                                  const SizedBox(height: 3),
                                  Text(c.summary, style: T.meta),
                                  if (c.hint.isNotEmpty) ...[
                                    const SizedBox(height: 4),
                                    Text('Fix: ${c.hint}', style: T.meta.copyWith(color: C.soft, fontSize: 12)),
                                  ],
                                ],
                              ),
                            ),
                          ],
                        ),
                      ),
                  ],
                ),

              if (rep != null && rep.rawLines.isNotEmpty)
                Padding(
                  padding: const EdgeInsets.fromLTRB(16, 12, 16, 0),
                  child: Material(
                    color: C.panel,
                    shape: RoundedRectangleBorder(
                      borderRadius: BorderRadius.circular(4),
                      side: const BorderSide(color: C.line),
                    ),
                    clipBehavior: Clip.antiAlias,
                    child: ExpansionTile(
                      initiallyExpanded: _rawOpen,
                      onExpansionChanged: (v) => setState(() => _rawOpen = v),
                      title: Text('Raw Board Data (${rep.rawLines.length} lines, redacted)', style: T.row),
                      iconColor: C.muted,
                      collapsedIconColor: C.muted,
                      shape: const Border(),
                      collapsedShape: const Border(),
                      children: [
                        const Divider(color: C.line),
                        Padding(
                          padding: const EdgeInsets.all(12),
                          child: SelectableText(
                            rep.rawLines.join('\n'),
                            style: T.code.copyWith(fontSize: 11, color: C.soft),
                          ),
                        ),
                      ],
                    ),
                  ),
                ),
            ],
          ),
        );
      },
    );
  }

  Widget _kv(String k, String v) => Padding(
    padding: const EdgeInsets.symmetric(vertical: 4),
    child: Row(
      crossAxisAlignment: CrossAxisAlignment.start,
      children: [
        SizedBox(width: 112, child: Text(k, style: T.meta)),
        Expanded(child: Text(v, style: T.code.copyWith(color: C.text, fontSize: 12))),
      ],
    ),
  );
}
