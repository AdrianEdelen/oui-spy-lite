// The MCP tab's Reports and Intel. Reports: how often they come (off, every few hours, daily at
// a time), one written now, and the list, newest first. Intel: what the model makes of the
// devices the app saw, on request or by itself for each new alert.
import 'dart:async';

import 'package:flutter/material.dart';

import '../data/car_screen.dart' show CarScreen;
import '../data/lookup.dart';
import '../data/mcp_grants.dart';
import '../data/mcp_intel.dart';
import '../data/mcp_reports.dart';
import '../main.dart';
import '../theme.dart';
import 'mcp_settings_view.dart';

/// Which grants a report or intel reads, in a line.
String _reads(McpAccess a, List<String> keys) {
  final yes = [for (final k in keys) if (a.granted(k)) grantOf(k).label];
  return '${yes.isEmpty ? 'Device health only' : 'Reads ${yes.join(', ')}'}  ·  positions ${a.loc ? 'included' : 'off'}';
}

Widget _needs(BuildContext context, String what, String grant) => Center(
  child: Padding(
    padding: const EdgeInsets.symmetric(horizontal: 32, vertical: 36),
    child: Column(
      mainAxisSize: MainAxisSize.min,
      children: [
        const IconTile(Ph.lockKey, C.amber, size: 52),
        const SizedBox(height: 14),
        Text('$what needs $grant', textAlign: TextAlign.center, style: T.h2.copyWith(fontSize: 16)),
        const SizedBox(height: 6),
        Text('Grant it in Settings > MCP: until then the model is given none of it.', textAlign: TextAlign.center, style: T.meta.copyWith(fontSize: 13, height: 1.45)),
        const SizedBox(height: 16),
        Btn(
          'Settings > MCP',
          icon: Ph.gearSix,
          color: C.violet,
          onTap: () => Navigator.of(context).push(MaterialPageRoute(builder: (_) => const McpSettingsView())),
        ),
      ],
    ),
  ),
);

// ------------------------------------------------------------------ reports

class McpReportsPane extends StatefulWidget {
  const McpReportsPane({super.key, this.lead = const []});

  /// The tab's own keys, over this half's in the column on a car's screen.
  final List<Widget> lead;
  @override
  State<McpReportsPane> createState() => _ReportsState();
}

class _ReportsState extends State<McpReportsPane> {
  final open = <McpReport>{};
  McpReports get r => McpReports.I;

  Future<void> _daily() async {
    final t = await showTimePicker(context: context, initialTime: TimeOfDay(hour: r.dailyAt ~/ 60, minute: r.dailyAt % 60));
    if (t != null) await r.setUp(ReportEvery.daily, dailyAt: t.hour * 60 + t.minute);
  }

  @override
  Widget build(BuildContext context) => ListenableBuilder(
    listenable: Listenable.merge([r, McpAccess.I]),
    builder: (context, _) {
      final a = McpAccess.I;
      final next = r.next;
      final title = Text('REPORTS COME', style: T.silk);
      final every = Seg<ReportEvery>(
        items: const [(ReportEvery.off, 'Off'), (ReportEvery.hours, 'Every'), (ReportEvery.daily, 'Daily')],
        value: r.every,
        color: C.violet,
        onChanged: (e) => e == ReportEvery.daily ? _daily() : r.setUp(e),
      );
      final hours = [for (final h in const [1, 2, 4, 6, 12, 24]) Chip2('${h}h', on: r.hours == h, color: C.violet, onTap: () => r.setUp(ReportEvery.hours, hours: h))];
      Widget at({bool wide = false}) => Btn(
        'At ${(r.dailyAt ~/ 60).toString().padLeft(2, '0')}:${(r.dailyAt % 60).toString().padLeft(2, '0')}',
        icon: Ph.clock,
        color: C.violet,
        expand: wide,
        onTap: _daily,
      );
      final nextSays = Text(
        next == null ? 'Off: no reports until you set when they come.' : 'Next: ${reportTime(next)}, covering the time since the last one.',
        style: T.meta.copyWith(color: next == null ? null : C.soft, height: 1.4),
      );
      final reads = Text(_reads(a, const ['devices', 'drones', 'wardrive', 'sensors', 'mesh']), style: T.meta.copyWith(height: 1.4));
      final write = Btn(
        r.running ? 'Writing...' : 'Write one now',
        icon: Ph.notepad,
        kind: BtnKind.filled,
        color: C.violet,
        expand: true,
        onTap: r.running ? null : () => unawaited(r.run()),
      );
      final none = Padding(
        padding: const EdgeInsets.fromLTRB(24, 24, 24, 0),
        child: Text('No reports yet. Each one sums up what came in since the last: new devices, alerts, drones, notable probes.', textAlign: TextAlign.center, style: T.meta.copyWith(height: 1.45)),
      );
      // a car's low, wide screen: when they come and the keys beside the reports
      if (CarSplit.of(context)) {
        return CarSplit(
          side: [
            ...widget.lead,
            write,
            title,
            every,
            if (r.every == ReportEvery.hours) CarWrap(children: hours),
            if (r.every == ReportEvery.daily) at(wide: true),
            nextSays,
            reads,
          ],
          child: ListView(
            padding: const EdgeInsets.only(top: 4, bottom: 12),
            children: [if (r.reports.isEmpty) none, for (final x in r.reports) _report(x)],
          ),
        );
      }
      return ListView(
        padding: const EdgeInsets.only(bottom: 20),
        children: [
          Panel(
            margin: const EdgeInsets.fromLTRB(16, 4, 16, 8),
            child: Column(
              crossAxisAlignment: CrossAxisAlignment.stretch,
              children: [
                title,
                const SizedBox(height: 8),
                every,
                if (r.every == ReportEvery.hours) ...[
                  const SizedBox(height: 10),
                  Wrap(spacing: 6, runSpacing: 6, children: hours),
                ],
                if (r.every == ReportEvery.daily) ...[const SizedBox(height: 10), at()],
                const SizedBox(height: 10),
                nextSays,
                const SizedBox(height: 4),
                reads,
                const SizedBox(height: 12),
                write,
              ],
            ),
          ),
          if (r.reports.isEmpty) none,
          for (final x in r.reports) _report(x),
        ],
      );
    },
  );

  Widget _report(McpReport x) {
    final lines = x.text.split('\n');
    final long = lines.length > 7;
    final shown = open.contains(x) || !long ? x.text : lines.take(7).join('\n');
    final c = x.error ? C.red : C.violet, car = CarScreen.I.on;
    return Panel(
      margin: const EdgeInsets.fromLTRB(16, 4, 16, 6),
      edge: x.error ? C.red : null,
      onTap: long ? () => setState(() => open.contains(x) ? open.remove(x) : open.add(x)) : null,
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.stretch,
        children: [
          Row(
            children: [
              Icon(x.error ? Ph.warningCircle : Ph.notepad, size: 15, color: c),
              const SizedBox(width: 8),
              Expanded(
                child: Text(
                  '${reportTime(x.from)}  TO  ${reportTime(x.until)}'.toUpperCase(),
                  maxLines: car ? null : 1,
                  overflow: car ? null : TextOverflow.ellipsis,
                  style: TextStyle(fontFamily: mono, fontSize: 10, fontWeight: FontWeight.w600, letterSpacing: 1, color: c),
                ),
              ),
              InkWell(
                onTap: () => r.remove(x),
                child: car
                    ? const SizedBox.square(dimension: 40, child: Icon(Ph.x, size: 18, color: C.silk)) // (a finger's)
                    : const Padding(padding: EdgeInsets.all(4), child: Icon(Ph.x, size: 14, color: C.silkMark)),
              ),
            ],
          ),
          const SizedBox(height: 8),
          Text(shown, style: T.body.copyWith(color: x.error ? C.red : C.text, fontSize: 13.5, height: 1.45)),
          if (long) ...[
            const SizedBox(height: 6),
            Text(open.contains(x) ? 'LESS' : 'ALL ${lines.length} LINES', style: T.silk.copyWith(fontSize: 9, color: C.violet)),
          ],
          if (x.model.isNotEmpty) ...[const SizedBox(height: 6), Text(x.model.toUpperCase(), style: T.silk.copyWith(fontSize: 8.5))],
        ],
      ),
    );
  }
}

// ------------------------------------------------------------------ intel

class McpIntelPane extends StatelessWidget {
  const McpIntelPane({super.key, this.lead = const []});

  /// The tab's own keys, over this half's in the column on a car's screen.
  final List<Widget> lead;

  /// The devices worth a look: the alerts (newest first), then what was heard most in the last
  /// day, then any with a note; each once, at most [n].
  static List<String> candidates({int n = 40}) {
    final m = App.I.m;
    final out = <String>[];
    void add(String mac) {
      if (out.length < n && !out.contains(mac)) out.add(mac);
    }

    for (final a in m.alerts) {
      add(a.det.mac);
    }
    final recent = m.targets.values.where((t) => m.now - t.last < 24 * 3600).toList()..sort((x, y) => y.hits.compareTo(x.hits));
    for (final t in recent) {
      add(t.mac);
    }
    final noted = McpIntel.I.notes.values.toList()..sort((x, y) => y.at.compareTo(x.at));
    for (final x in noted) {
      add(x.mac);
    }
    return out;
  }

  @override
  Widget build(BuildContext context) => ListenableBuilder(
    listenable: Listenable.merge([McpIntel.I, McpAccess.I, App.I.m]),
    builder: (context, _) {
      final a = McpAccess.I;
      final intel = McpIntel.I;
      if (!a.granted('devices')) return carLead(context, lead, _needs(context, 'Intel', 'DEVICES'));
      final macs = candidates();
      final alerts = {for (final x in App.I.m.alerts) x.det.mac: x};
      final pending = [for (final mac in alerts.keys) if (!intel.notes.containsKey(mac)) mac];
      final limits = 'At most one every ${McpIntel.autoGap.inSeconds} s and ${McpIntel.autoPerDay} a day';
      const what = 'What the model makes of a device from all the app knows of it: maker, likely kind, why it may matter. Never where it was.';
      final look = Btn(
        'Look into ${pending.length > 8 ? 8 : pending.length} new alert${pending.length == 1 ? '' : 's'}',
        icon: Ph.sparkle,
        color: C.violet,
        expand: true,
        onTap: () async {
          for (final mac in pending.take(8)) {
            await intel.enrich(mac);
          }
        },
      );
      final list = [
        if (macs.isEmpty)
          Padding(
            padding: const EdgeInsets.fromLTRB(24, 24, 24, 0),
            child: Text('Nothing seen yet: devices show here as the app hears them.', textAlign: TextAlign.center, style: T.meta),
          ),
        for (final mac in macs) _IntelRow(mac, alert: alerts[mac]?.watch ?? (alerts.containsKey(mac) ? 'new device' : null)),
      ];
      // a car's low, wide screen: its switch and key beside the devices
      if (CarSplit.of(context)) {
        return CarSplit(
          side: [
            ...lead,
            CarSwitch('New alerts', state: intel.auto ? 'BY ITSELF' : 'ON REQUEST', color: intel.auto ? C.violet : C.silk, on: intel.auto, onChanged: intel.setAuto),
            if (pending.isNotEmpty) look,
            Text(limits, style: T.meta),
            Text(what, style: T.meta.copyWith(height: 1.4)),
          ],
          child: ListView(padding: const EdgeInsets.only(top: 4, bottom: 12), children: list),
        );
      }
      return ListView(
        padding: const EdgeInsets.only(bottom: 20),
        children: [
          Panel(
            margin: const EdgeInsets.fromLTRB(16, 4, 16, 8),
            padding: const EdgeInsets.fromLTRB(16, 10, 10, 12),
            child: Column(
              crossAxisAlignment: CrossAxisAlignment.stretch,
              children: [
                Row(
                  children: [
                    IconTile(Ph.detective, intel.auto ? C.violet : C.muted, size: 34),
                    const SizedBox(width: 12),
                    Expanded(
                      child: Column(
                        crossAxisAlignment: CrossAxisAlignment.start,
                        children: [
                          Text('Each new alert, by itself', style: T.item),
                          const SizedBox(height: 2),
                          Text(limits, style: T.meta),
                        ],
                      ),
                    ),
                    Switch(value: intel.auto, onChanged: intel.setAuto),
                  ],
                ),
                const SizedBox(height: 10),
                Text(what, style: T.meta.copyWith(height: 1.4)),
                if (pending.isNotEmpty) ...[const SizedBox(height: 12), look],
              ],
            ),
          ),
          ...list,
        ],
      );
    },
  );
}

class _IntelRow extends StatelessWidget {
  const _IntelRow(this.mac, {this.alert});
  final String mac;
  final String? alert;
  @override
  Widget build(BuildContext context) {
    final m = App.I.m;
    final intel = McpIntel.I;
    final t = m.targets[mac];
    final note = intel.notes[mac];
    final busy = intel.working.contains(mac), car = CarList.of(context);
    final maker = Lookup.I.vendor(mac) ?? '';
    final what = [if (maker.isNotEmpty) maker, if ((t?.type ?? '').isNotEmpty) t!.type, if ((t?.descr ?? '').isNotEmpty) t!.descr].join('  ·  ');
    return Panel(
      margin: const EdgeInsets.fromLTRB(16, 4, 16, 4),
      padding: const EdgeInsets.fromLTRB(14, 10, 8, 10),
      edge: note != null && !note.error ? C.violet : (alert != null ? C.hot : null),
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.stretch,
        children: [
          Row(
            children: [
              Expanded(
                child: Column(
                  crossAxisAlignment: CrossAxisAlignment.start,
                  children: [
                    Row(
                      children: [
                        Flexible(
                          child: Text(m.labelOf(mac, t?.name ?? ''), maxLines: car ? null : 1, overflow: car ? null : TextOverflow.ellipsis, style: T.row.copyWith(fontSize: 14)),
                        ),
                        if (alert != null) ...[const SizedBox(width: 8), Tag(alert!, color: C.hot)],
                      ],
                    ),
                    const SizedBox(height: 2),
                    Text(mac, style: T.code.copyWith(fontSize: 11.5)),
                    if (what.isNotEmpty) Text(what, maxLines: car ? null : 1, overflow: car ? null : TextOverflow.ellipsis, style: T.meta.copyWith(fontSize: 11.5)),
                  ],
                ),
              ),
              if (busy)
                const Padding(
                  padding: EdgeInsets.all(10),
                  child: SizedBox(width: 16, height: 16, child: CircularProgressIndicator(strokeWidth: 1.6, color: C.violet)),
                )
              else
                IconButton(
                  tooltip: note == null ? 'Look into it' : 'Ask again',
                  icon: Icon(note == null ? Ph.sparkle : Ph.arrowsClockwise, size: 18, color: C.violet),
                  onPressed: () => intel.enrich(mac),
                ),
            ],
          ),
          if (note != null) ...[
            const SizedBox(height: 8),
            Container(
              padding: const EdgeInsets.only(left: 10),
              decoration: BoxDecoration(
                border: Border(left: BorderSide(color: note.error ? C.red : C.violet, width: 2)),
              ),
              child: Text(note.text, style: T.body.copyWith(fontSize: 13, color: note.error ? C.red : C.text, height: 1.45)),
            ),
          ],
        ],
      ),
    );
  }
}
