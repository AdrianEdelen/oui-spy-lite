// OUI-SPY Doctor: strictly read-only 10-check board diagnostics for the app.
// Sends only read-only console verbs (`status`, `tlm`, `diag`, `blescan`, `det`).
// Hardware buzzer/LED self-tests live as explicit user-triggered buttons in DoctorView.
import 'dart:async';
import 'dart:convert';

import 'backend.dart';
import 'blue_modes.dart' show Board, ouispyBlueKind, redact;
import 'exp_flags.dart';
import 'recon_gps.dart';
import 'settings.dart';

enum DoctorStatus { pass, warn, fail, skip }

class DoctorCheck {
  const DoctorCheck({
    required this.id,
    required this.title,
    required this.status,
    required this.summary,
    this.hint = '',
  });

  final String id;
  final String title;
  final DoctorStatus status;
  final String summary;
  final String hint;
}

class BoardSnapshot {
  BoardSnapshot({
    this.transport = '',
    this.nodeId = '',
    this.kind = '',
    this.fw = '',
    this.mode = '',
    this.chipRev,
    this.cores,
    this.mhz,
    this.flashMb,
    this.part = '',
    this.otaPending,
    this.resetReason,
    this.crash = '',
    this.uptimeS,
    this.heapFree,
    this.heapMin,
    this.heapLargest,
    this.psramFree,
    this.psramLargest,
    this.nvsFree,
    this.nvsUsed,
    this.nvsTotal,
    this.wdOn,
    this.filters,
    this.wdWifi0,
    this.wdBle0,
    this.wdWifi1,
    this.wdBle1,
    this.buzzVol,
    this.buzzMask,
    this.buzzCatCount,
    this.buzzCatIds,
    this.buzzerOn,
    this.ledOn,
    this.blePct,
    this.blePassive,
    this.batMv,
    this.batPct,
    this.batCharging,
    this.hasDiag = false,
    this.hasTlm = false,
    this.hasLiteFields = false,
  });

  String transport;
  String nodeId;
  String kind;
  String fw;
  String mode;
  int? chipRev;
  int? cores;
  int? mhz;
  int? flashMb;
  String part;
  bool? otaPending;
  int? resetReason;
  String crash;
  int? uptimeS;
  int? heapFree;
  int? heapMin;
  int? heapLargest;
  int? psramFree;
  int? psramLargest;
  int? nvsFree;
  int? nvsUsed;
  int? nvsTotal;
  bool? wdOn;
  int? filters;
  int? wdWifi0;
  int? wdBle0;
  int? wdWifi1;
  int? wdBle1;
  int? buzzVol;
  int? buzzMask;
  int? buzzCatCount;
  List<String>? buzzCatIds;
  bool? buzzerOn;
  bool? ledOn;
  int? blePct;
  bool? blePassive;
  int? batMv;
  int? batPct;
  bool? batCharging;
  bool hasDiag;
  bool hasTlm;
  bool hasLiteFields;

  int? get wdWifiDelta => (wdWifi0 != null && wdWifi1 != null) ? wdWifi1! - wdWifi0! : null;
  int? get wdBleDelta => (wdBle0 != null && wdBle1 != null) ? wdBle1! - wdBle0! : null;

  void applyBuzzCfg(Map<String, dynamic> j) {
    hasLiteFields = true;
    buzzVol = _int(j['vol']) ?? buzzVol;
    buzzMask = _int(j['mask']) ?? buzzMask;
    if (j.containsKey('on')) buzzerOn = _bool(j['on']);
    final cats = j['cats'];
    if (cats is List) {
      final ids = <String>[];
      for (final item in cats) {
        if (item is Map && item['id'] is String && (item['id'] as String).isNotEmpty) {
          ids.add(item['id'] as String);
        }
      }
      if (ids.isNotEmpty) {
        buzzCatIds = ids;
        buzzCatCount = ids.length;
      }
    }
  }

  void applyDiag(Map<String, dynamic> j) {
    hasDiag = true;
    nodeId = _str(j['id'], nodeId);
    kind = _str(j['kind'], kind);
    fw = _str(j['fw'], fw);
    mode = _str(j['mode'], mode);
    chipRev = _int(j['chip_rev']) ?? chipRev;
    cores = _int(j['cores']) ?? cores;
    mhz = _int(j['mhz']) ?? mhz;
    flashMb = _int(j['flash_mb']) ?? flashMb;
    part = _str(j['part'], part);
    if (j.containsKey('ota_pending')) otaPending = _bool(j['ota_pending']);
    resetReason = _int(j['reset']) ?? resetReason;
    if (j.containsKey('crash')) crash = '${j['crash'] ?? ''}'.trim();
    uptimeS = _int(j['up_s']) ?? uptimeS;
    heapFree = _int(j['heap']) ?? heapFree;
    heapMin = _int(j['heap_min']) ?? heapMin;
    heapLargest = _int(j['heap_big']) ?? heapLargest;
    psramFree = _int(j['psram']) ?? psramFree;
    psramLargest = _int(j['psram_big']) ?? psramLargest;
    nvsFree = _int(j['nvs_free']) ?? nvsFree;
    nvsUsed = _int(j['nvs_used']) ?? nvsUsed;
    nvsTotal = _int(j['nvs_tot']) ?? nvsTotal;
    if (j.containsKey('wd')) wdOn = _bool(j['wd']);
    filters = _int(j['filters']) ?? filters;
    if (j.containsKey('bvol') && j.containsKey('bmask')) {
      hasLiteFields = true;
      buzzVol = _int(j['bvol']) ?? buzzVol;
      buzzMask = _int(j['bmask']) ?? buzzMask;
    }
    if (j.containsKey('bcats')) buzzCatCount = _int(j['bcats']) ?? buzzCatCount;
    if (j.containsKey('bon')) buzzerOn = _bool(j['bon']);
    if (j.containsKey('lon')) ledOn = _bool(j['lon']);
    blePct = _int(j['ble_pct']) ?? blePct;
    if (j.containsKey('ble_passive')) blePassive = _bool(j['ble_passive']);
  }

  void applyTlm(Map<String, dynamic> j) {
    hasTlm = true;
    nodeId = _str(j['id'], nodeId);
    kind = _str(j['kind'], kind);
    mode = _str(j['app'], mode);
    uptimeS ??= _int(j['up']);
    heapFree ??= _int(j['heap']);
    nvsFree ??= _int(j['nvs']);
    filters ??= _int(j['filters']);
    if (j.containsKey('wdon')) wdOn = _bool(j['wdon']);
    if (j.containsKey('bvol') && j.containsKey('bmask')) {
      hasLiteFields = true;
      buzzVol = _int(j['bvol']) ?? buzzVol;
      buzzMask = _int(j['bmask']) ?? buzzMask;
    }
    if (j.containsKey('bcats')) buzzCatCount = _int(j['bcats']) ?? buzzCatCount;
    if (j.containsKey('bon')) buzzerOn = _bool(j['bon']);
    if (j.containsKey('lon')) ledOn = _bool(j['lon']);
    batMv = _int(j['bat_mv']) ?? batMv;
    batPct = _int(j['bat_pct']) ?? batPct;
    if (j.containsKey('chg')) batCharging = _bool(j['chg']);
    final wd = j['wd'];
    if (wd is List && wd.length >= 2) {
      final w = _int(wd[0]);
      final b = _int(wd[1]);
      if (w != null && b != null) {
        if (wdWifi0 == null) {
          wdWifi0 = w;
          wdBle0 = b;
        }
        wdWifi1 = w;
        wdBle1 = b;
      }
    }
  }
}

class DoctorReport {
  const DoctorReport({
    required this.timestamp,
    required this.snapshot,
    required this.checks,
    required this.rawLines,
  });

  final DateTime timestamp;
  final BoardSnapshot snapshot;
  final List<DoctorCheck> checks;
  final List<String> rawLines;

  int get passCount => checks.where((c) => c.status == DoctorStatus.pass).length;
  int get warnCount => checks.where((c) => c.status == DoctorStatus.warn).length;
  int get failCount => checks.where((c) => c.status == DoctorStatus.fail).length;
  int get skipCount => checks.where((c) => c.status == DoctorStatus.skip).length;

  String get overallLabel {
    if (failCount > 0) return '$failCount failing';
    if (warnCount > 0) return '$warnCount warning${warnCount == 1 ? '' : 's'}';
    if (passCount > 0) return 'All clear';
    return 'No data';
  }

  String toPlainText() {
    final buf = StringBuffer()
      ..writeln('OUI-SPY Doctor Report')
      ..writeln('Time: ${timestamp.toUtc().toIso8601String()}')
      ..writeln('Summary: $passCount pass, $warnCount warn, $failCount fail, $skipCount skip')
      ..writeln('Board: ${snapshot.nodeId.isEmpty ? 'unknown' : snapshot.nodeId}'
          '${snapshot.kind.isEmpty ? '' : ' (${snapshot.kind})'}'
          '${snapshot.fw.isEmpty ? '' : ' · ${snapshot.fw}'}'
          '${snapshot.transport.isEmpty ? '' : ' via ${snapshot.transport}'}')
      ..writeln();
    for (final c in checks) {
      final tag = c.status.name.toUpperCase();
      buf.writeln('[$tag] ${c.title}: ${c.summary}');
      if (c.hint.isNotEmpty) buf.writeln('       Fix: ${c.hint}');
    }
    if (rawLines.isNotEmpty) {
      buf.writeln();
      buf.writeln('--- Raw (redacted) ---');
      for (final l in rawLines) {
        buf.writeln(redact(l));
      }
    }
    return buf.toString().trimRight();
  }
}

class GpsSample {
  const GpsSample({required this.lat, required this.lon, required this.accuracyM, required this.ageS});
  final double lat;
  final double lon;
  final double accuracyM;
  final double ageS;
}

class BoardDoctor {
  BoardDoctor({
    required this.attached,
    required this.transport,
    required this.send,
    required this.consoleStream,
    this.initialFw = '',
    this.initialNodeId = '',
    this.initialMode = '',
    this.initialKind = '',
    this.expectedBuzzMask,
    this.quickSilenceActive = false,
    this.gpsProvider,
    this.sampleDuration = const Duration(seconds: 5),
    this.probeTimeout = const Duration(milliseconds: 2000),
    this.clock,
  });

  factory BoardDoctor.fromLive({Settings? settings, Duration sampleDuration = const Duration(seconds: 5)}) {
    final b = Board.I;
    final s = settings;
    return BoardDoctor(
      attached: () => b.attached,
      transport: () => b.transportLabel,
      send: b.send,
      consoleStream: () => b.consoleStream,
      initialFw: b.firmware,
      initialNodeId: b.nodeId,
      initialMode: b.modeId,
      initialKind: b.fwKind,
      expectedBuzzMask: s == null ? null : Board.catMaskFromSettings(s),
      quickSilenceActive: s?.quickSilence ?? false,
      gpsProvider: () {
        final p = ReconGps.I.last;
        if (p == null) return null;
        final ageS = DateTime.now().difference(p.timestamp).inMilliseconds / 1000.0;
        return GpsSample(lat: p.latitude, lon: p.longitude, accuracyM: p.accuracy, ageS: ageS < 0 ? 0 : ageS);
      },
      sampleDuration: sampleDuration,
    );
  }

  final bool Function() attached;
  final String Function() transport;
  final Future<bool> Function(String cmd) send;
  final Stream<ConsoleLine>? Function() consoleStream;
  final String initialFw;
  final String initialNodeId;
  final String initialMode;
  final String initialKind;
  final int? expectedBuzzMask;
  final bool quickSilenceActive;
  final GpsSample? Function()? gpsProvider;
  final Duration sampleDuration;
  final Duration probeTimeout;
  final DateTime Function()? clock;

  Future<DoctorReport> run({void Function(String step, double progress)? onProgress}) async {
    final now = clock?.call() ?? DateTime.now();
    final snap = BoardSnapshot(
      transport: transport(),
      nodeId: initialNodeId,
      kind: initialKind,
      fw: initialFw,
      mode: initialMode,
    );
    final raw = <String>[];

    if (!attached()) {
      onProgress?.call('No board connected', 1.0);
      return DoctorReport(
        timestamp: now,
        snapshot: snap,
        checks: [
          const DoctorCheck(
            id: 'link',
            title: 'Link & Console',
            status: DoctorStatus.fail,
            summary: 'No OUI-SPY board connected.',
            hint: 'Connect your OUI-SPY over Bluetooth or USB in Settings, then run Doctor again.',
          ),
          for (final (id, title) in const [
            ('identity', 'Firmware & Identity'),
            ('memory', 'Memory & Storage'),
            ('stability', 'Reset & Stability'),
            ('ble', 'BLE Scan Duty'),
            ('detector', 'Detector & Filters'),
            ('wifi_rf', 'Wi-Fi RF Intake'),
            ('ble_rf', 'BLE RF Intake'),
            ('buzzer', 'Buzzer & Mute Mask'),
          ])
            DoctorCheck(id: id, title: title, status: DoctorStatus.skip, summary: 'Board offline.'),
          _checkGps(gpsProvider?.call()),
        ],
        rawLines: raw,
      );
    }

    final stream = consoleStream();
    var linesHeard = 0;
    final sub = stream?.listen((c) {
      if (c.src == 'phone') return;
      final line = c.line.trim();
      if (line.isEmpty) return;
      linesHeard++;
      if (raw.length < 40) raw.add(redact(line));
      _parseLine(line, snap);
    });

    try {
      onProgress?.call('Querying board identity...', 0.15);
      final probeCmds = ExpFlags.customAlertTones
          ? const ['status', 'diag', 'tlm', 'buzzcfg', 'blescan', 'det']
          : const ['status', 'diag', 'tlm', 'blescan', 'det'];
      for (final (i, cmd) in probeCmds.indexed) {
        if (i > 0) await Future<void>.delayed(const Duration(milliseconds: 80));
        await send(cmd);
      }
      await Future<void>.delayed(probeTimeout);

      if (sampleDuration > Duration.zero) {
        onProgress?.call('Sampling live RF intake (${sampleDuration.inSeconds}s)...', 0.55);
        await Future<void>.delayed(sampleDuration);
        await send('tlm');
        await Future<void>.delayed(probeTimeout);
      } else {
        onProgress?.call('Evaluating checks...', 0.8);
      }
    } finally {
      await sub?.cancel();
    }

    onProgress?.call('Done', 1.0);
    return DoctorReport(
      timestamp: now,
      snapshot: snap,
      checks: evaluateChecks(
        snap,
        linesHeard: linesHeard,
        expectedBuzzMask: expectedBuzzMask,
        quickSilenceActive: quickSilenceActive,
        gps: gpsProvider?.call(),
      ),
      rawLines: raw,
    );
  }

  void _parseLine(String line, BoardSnapshot snap) {
    if (ExpFlags.customAlertTones && line.startsWith('BUZZCFG ')) {
      final j = _tryJson(line.substring(8));
      if (j != null) snap.applyBuzzCfg(j);
      return;
    }
    if (line.startsWith('DIAG ')) {
      final j = _tryJson(line.substring(5));
      if (j != null) snap.applyDiag(j);
      return;
    }
    if (line.startsWith('TLM ')) {
      final j = _tryJson(line.substring(4));
      if (j != null) snap.applyTlm(j);
      return;
    }
    if (line.startsWith('RST ')) {
      final j = _tryJson(line.substring(4));
      if (j != null) {
        snap.nodeId = _str(j['node'] ?? j['id'], snap.nodeId);
        snap.fw = _str(j['fw'], snap.fw);
      }
      return;
    }
    final bm = RegExp(r'^OK blescan\s+(\d+)\s*%?(?:\s+(passive|active))?').firstMatch(line);
    if (bm != null) {
      snap.blePct = int.tryParse(bm[1]!);
      if (bm[2] != null) snap.blePassive = bm[2] == 'passive';
      return;
    }
    final am = RegExp(r'^OK audio\s+(?:buzzer=)?([01])\s+(?:led=)?([01])').firstMatch(line);
    if (am != null) {
      snap.buzzerOn = am[1] == '1';
      snap.ledOn = am[2] == '1';
    }
  }

  static List<DoctorCheck> evaluateChecks(
    BoardSnapshot s, {
    required int linesHeard,
    int? expectedBuzzMask,
    bool quickSilenceActive = false,
    GpsSample? gps,
  }) {
    final checks = <DoctorCheck>[];

    // 1. Link & Console
    if (linesHeard == 0 && !s.hasTlm && !s.hasDiag) {
      checks.add(const DoctorCheck(
        id: 'link',
        title: 'Link & Console',
        status: DoctorStatus.fail,
        summary: 'Board did not answer console commands.',
        hint: 'Check your USB data cable or reconnect Bluetooth, then try again.',
      ));
    } else if (!s.hasTlm && !s.hasDiag) {
      checks.add(DoctorCheck(
        id: 'link',
        title: 'Link & Console',
        status: DoctorStatus.warn,
        summary: 'Heard $linesHeard line(s), but no TLM/DIAG JSON.',
        hint: 'Verify the board is running OUI-SPY Lite firmware rather than legacy firmware.',
      ));
    } else {
      checks.add(DoctorCheck(
        id: 'link',
        title: 'Link & Console',
        status: DoctorStatus.pass,
        summary: 'Connected${s.transport.isEmpty ? '' : ' via ${s.transport}'} · $linesHeard console line(s) received.',
      ));
    }

    // 2. Firmware & Identity
    if (s.kind.isEmpty && s.fw.isEmpty) {
      checks.add(const DoctorCheck(
        id: 'identity',
        title: 'Firmware & Identity',
        status: DoctorStatus.fail,
        summary: 'Could not determine firmware kind or build stamp.',
        hint: 'Reconnect the board or flash OUI-SPY Lite firmware.',
      ));
    } else if (s.kind == ouispyBlueKind && (!s.hasDiag || !s.hasLiteFields)) {
      checks.add(DoctorCheck(
        id: 'identity',
        title: 'Firmware & Identity',
        status: DoctorStatus.warn,
        summary: 'Stock ouispyblue${s.fw.isEmpty ? '' : ' (${s.fw})'} without Lite diagnostics.',
        hint: 'Install OUI-SPY Lite firmware from Settings to unlock volume, distinct beeps, and full Doctor checks.',
      ));
    } else {
      final idPart = s.nodeId.isEmpty ? '' : ' · ${s.nodeId}';
      checks.add(DoctorCheck(
        id: 'identity',
        title: 'Firmware & Identity',
        status: DoctorStatus.pass,
        summary: '${s.kind.isEmpty ? 'unknown' : s.kind}${s.fw.isEmpty ? '' : ' · ${s.fw}'}$idPart',
      ));
    }

    // 3. Memory & Storage
    if (s.heapFree == null && s.nvsFree == null) {
      checks.add(const DoctorCheck(
        id: 'memory',
        title: 'Memory & Storage',
        status: DoctorStatus.skip,
        summary: 'No heap or NVS stats received.',
      ));
    } else {
      final heap = s.heapFree;
      final big = s.heapLargest;
      final nvs = s.nvsFree;
      final parts = <String>[
        if (heap != null) 'Heap ${formatBytes(heap)}',
        if (s.heapMin != null) 'min ${formatBytes(s.heapMin!)}',
        if (big != null) 'block ${formatBytes(big)}',
        if (s.psramFree != null && s.psramFree! > 0) 'PSRAM ${formatBytes(s.psramFree!)}',
        if (nvs != null) 'NVS $nvs${s.nvsTotal != null ? '/${s.nvsTotal}' : ''} free',
        if (s.part.isNotEmpty) s.part,
      ];
      final summary = parts.join(' · ');
      if ((heap != null && heap < 30000) || (big != null && big < 12000) || (nvs != null && nvs < 20)) {
        checks.add(DoctorCheck(
          id: 'memory',
          title: 'Memory & Storage',
          status: DoctorStatus.fail,
          summary: summary,
          hint: 'Low memory or NVS space. Reboot the board or remove unused custom signatures.',
        ));
      } else if ((heap != null && heap < 60000) || (nvs != null && nvs < 60) || s.otaPending == true) {
        checks.add(DoctorCheck(
          id: 'memory',
          title: 'Memory & Storage',
          status: DoctorStatus.warn,
          summary: '$summary${s.otaPending == true ? ' · OTA verify pending' : ''}',
          hint: s.otaPending == true
              ? 'New firmware is awaiting verification; let it stay booted briefly.'
              : 'Memory or NVS headroom is getting tight.',
        ));
      } else {
        checks.add(DoctorCheck(
          id: 'memory',
          title: 'Memory & Storage',
          status: DoctorStatus.pass,
          summary: summary,
        ));
      }
    }

    // 4. Reset & Stability
    if (!s.hasDiag) {
      checks.add(const DoctorCheck(
        id: 'stability',
        title: 'Reset & Stability',
        status: DoctorStatus.skip,
        summary: 'Requires OUI-SPY Lite v0.2+ firmware (diag).',
      ));
    } else {
      final rr = s.resetReason ?? 0;
      final label = resetReasonLabel(rr);
      final up = s.uptimeS != null ? formatUptime(s.uptimeS!) : 'unknown';
      if (s.crash.isNotEmpty || const {4, 5, 6, 7}.contains(rr)) {
        checks.add(DoctorCheck(
          id: 'stability',
          title: 'Reset & Stability',
          status: DoctorStatus.fail,
          summary: 'Reset: $label · uptime $up${s.crash.isNotEmpty ? ' · crash: ${s.crash}' : ''}',
          hint: 'Board hit a crash or watchdog reset. Copy this report before reflashing or reporting.',
        ));
      } else if (rr == 9 || ((s.uptimeS ?? 99) < 10 && rr != 1 && rr != 3 && rr != 0)) {
        checks.add(DoctorCheck(
          id: 'stability',
          title: 'Reset & Stability',
          status: DoctorStatus.warn,
          summary: 'Reset: $label · uptime $up',
          hint: 'Check USB power cable or battery voltage for brownouts or unexpected resets.',
        ));
      } else {
        checks.add(DoctorCheck(
          id: 'stability',
          title: 'Reset & Stability',
          status: DoctorStatus.pass,
          summary: 'Reset: $label · uptime $up · no crash recorded.',
        ));
      }
    }

    // 5. BLE Scan Duty
    if (s.blePct == null) {
      checks.add(const DoctorCheck(
        id: 'ble',
        title: 'BLE Scan Duty',
        status: DoctorStatus.warn,
        summary: 'BLE scan duty not reported.',
        hint: 'Check Settings > Advanced > BLE Scan Duty.',
      ));
    } else if (s.blePct! < 15) {
      checks.add(DoctorCheck(
        id: 'ble',
        title: 'BLE Scan Duty',
        status: DoctorStatus.fail,
        summary: 'Duty ${s.blePct}%${s.blePassive == true ? ' (passive)' : ''}.',
        hint: 'Raise BLE Scan Duty to 30%–70% in Settings > Advanced.',
      ));
    } else {
      checks.add(DoctorCheck(
        id: 'ble',
        title: 'BLE Scan Duty',
        status: DoctorStatus.pass,
        summary: 'Duty ${s.blePct}%${s.blePassive == null ? '' : (s.blePassive! ? ' · passive' : ' · active')}.',
      ));
    }

    // 6. Detector & Filters
    if (s.filters == null && s.mode.isEmpty) {
      checks.add(const DoctorCheck(
        id: 'detector',
        title: 'Detector & Filters',
        status: DoctorStatus.skip,
        summary: 'No detector state received.',
      ));
    } else if (s.filters == 0) {
      checks.add(DoctorCheck(
        id: 'detector',
        title: 'Detector & Filters',
        status: DoctorStatus.fail,
        summary: '0 active signature filters loaded (mode: ${s.mode.isEmpty ? 'unknown' : s.mode}).',
        hint: 'Enable at least one detection preset in Settings > What to Detect.',
      ));
    } else if (s.mode.isNotEmpty && s.mode != 'detector') {
      checks.add(DoctorCheck(
        id: 'detector',
        title: 'Detector & Filters',
        status: DoctorStatus.warn,
        summary: 'Mode is "${s.mode}" (${s.filters ?? '?'} filters loaded).',
        hint: 'Tap Start Tracking on the Track tab to switch back to Detector mode.',
      ));
    } else {
      checks.add(DoctorCheck(
        id: 'detector',
        title: 'Detector & Filters',
        status: DoctorStatus.pass,
        summary: 'Detector active · ${s.filters ?? '?'} filters loaded.',
      ));
    }

    // 7. Wi-Fi RF Intake
    final wdWifi = s.wdWifiDelta;
    if (wdWifi == null || (s.wdOn == false && wdWifi == 0)) {
      checks.add(DoctorCheck(
        id: 'wifi_rf',
        title: 'Wi-Fi RF Intake',
        status: DoctorStatus.skip,
        summary: s.wdOn == false ? 'Tracking is paused (wd off).' : 'Need two TLM samples to measure Wi-Fi intake.',
      ));
    } else if (wdWifi < 0) {
      checks.add(DoctorCheck(
        id: 'wifi_rf',
        title: 'Wi-Fi RF Intake',
        status: DoctorStatus.warn,
        summary: 'Wi-Fi counter reset during sample (${s.wdWifi0} → ${s.wdWifi1}).',
        hint: 'Board likely rebooted mid-sample. Run Doctor again after it stabilizes.',
      ));
    } else if (wdWifi > 0) {
      checks.add(DoctorCheck(
        id: 'wifi_rf',
        title: 'Wi-Fi RF Intake',
        status: DoctorStatus.pass,
        summary: '+$wdWifi Wi-Fi packets/devices during sample (total ${s.wdWifi1}).',
      ));
    } else {
      checks.add(DoctorCheck(
        id: 'wifi_rf',
        title: 'Wi-Fi RF Intake',
        status: DoctorStatus.warn,
        summary: '0 new Wi-Fi frames during sample (total ${s.wdWifi1}).',
        hint: 'Move near an active Wi-Fi AP or check the board antenna.',
      ));
    }

    // 8. BLE RF Intake
    final wdBle = s.wdBleDelta;
    if (wdBle == null || (s.wdOn == false && wdBle == 0)) {
      checks.add(DoctorCheck(
        id: 'ble_rf',
        title: 'BLE RF Intake',
        status: DoctorStatus.skip,
        summary: s.wdOn == false ? 'Tracking is paused (wd off).' : 'Need two TLM samples to measure BLE intake.',
      ));
    } else if (wdBle < 0) {
      checks.add(DoctorCheck(
        id: 'ble_rf',
        title: 'BLE RF Intake',
        status: DoctorStatus.warn,
        summary: 'BLE counter reset during sample (${s.wdBle0} → ${s.wdBle1}).',
        hint: 'Board likely rebooted mid-sample. Run Doctor again after it stabilizes.',
      ));
    } else if (wdBle > 0) {
      checks.add(DoctorCheck(
        id: 'ble_rf',
        title: 'BLE RF Intake',
        status: DoctorStatus.pass,
        summary: '+$wdBle BLE adverts/devices during sample (total ${s.wdBle1}).',
      ));
    } else {
      checks.add(DoctorCheck(
        id: 'ble_rf',
        title: 'BLE RF Intake',
        status: DoctorStatus.warn,
        summary: '0 new BLE adverts during sample (total ${s.wdBle1}).',
        hint: 'Confirm BLE scan duty is >= 30% and a Bluetooth device is advertising nearby.',
      ));
    }

    // 9. Buzzer & Mute Mask (reports board state directly; phone sounds are independent)
    if (!s.hasLiteFields) {
      checks.add(const DoctorCheck(
        id: 'buzzer',
        title: 'Buzzer & Mute Mask',
        status: DoctorStatus.skip,
        summary: 'Stock firmware does not report buzzer volume or category mask.',
      ));
    } else {
      final maskHex = '0x${(s.buzzMask ?? 0).toRadixString(16).padLeft(2, '0')}';
      if (s.buzzerOn == false) {
        checks.add(DoctorCheck(
          id: 'buzzer',
          title: 'Buzzer & Mute Mask',
          status: DoctorStatus.warn,
          summary: quickSilenceActive
              ? 'Hardware buzzer muted by Quick Silence (vol ${s.buzzVol ?? 0}%, mask $maskHex).'
              : 'Hardware buzzer is OFF (vol ${s.buzzVol ?? 0}%, mask $maskHex).',
          hint: quickSilenceActive
              ? 'Tap Silenced in the top bar when you want beeps back.'
              : 'Toggle Board Buzzer on in Settings to hear detections.',
        ));
      } else if ((s.buzzVol ?? 0) == 0) {
        checks.add(DoctorCheck(
          id: 'buzzer',
          title: 'Buzzer & Mute Mask',
          status: DoctorStatus.warn,
          summary: 'Board buzzer volume is 0% (mask $maskHex).',
          hint: 'Raise Board Buzzer Volume in Settings or tap Board Vol on the Track tab.',
        ));
      } else {
        checks.add(DoctorCheck(
          id: 'buzzer',
          title: 'Buzzer & Mute Mask',
          status: DoctorStatus.pass,
          summary: 'Buzzer ON · vol ${s.buzzVol ?? 0}% · mask $maskHex.',
        ));
      }
    }

    // 10. Phone GPS (omit raw lat/lon so copied reports do not leak precise location)
    checks.add(_checkGps(gps));
    return checks;
  }

  static DoctorCheck _checkGps(GpsSample? gps) {
    if (gps == null) {
      return const DoctorCheck(
        id: 'phone_gps',
        title: 'Phone GPS',
        status: DoctorStatus.warn,
        summary: 'No phone GPS fix yet.',
        hint: 'Allow Location permission and step outside if you want detections geolocated on the map.',
      );
    }
    if (gps.ageS > 120) {
      return DoctorCheck(
        id: 'phone_gps',
        title: 'Phone GPS',
        status: DoctorStatus.warn,
        summary: 'Last fix is ${gps.ageS.round()}s old (±${gps.accuracyM.round()} m).',
        hint: 'Move outdoors or wake Location services for fresher coordinates.',
      );
    }
    if (gps.accuracyM > 100) {
      return DoctorCheck(
        id: 'phone_gps',
        title: 'Phone GPS',
        status: DoctorStatus.warn,
        summary: 'Fix accuracy is coarse (±${gps.accuracyM.round()} m).',
        hint: 'Wait a moment with clear sky view for a tighter fix.',
      );
    }
    return DoctorCheck(
      id: 'phone_gps',
      title: 'Phone GPS',
      status: DoctorStatus.pass,
      summary: 'Fix OK · ±${gps.accuracyM.round()} m · ${gps.ageS.round()}s ago.',
    );
  }
}

Map<String, dynamic>? _tryJson(String s) {
  try {
    final v = jsonDecode(s);
    return v is Map<String, dynamic> ? v : null;
  } catch (_) {
    return null;
  }
}

String _str(Object? v, String fallback) => (v is String && v.isNotEmpty) ? v : fallback;
int? _int(Object? v) => v is num ? v.round() : (v is String ? int.tryParse(v) : null);
bool? _bool(Object? v) => v is bool ? v : (v is num ? v != 0 : (v == '1' || v == 'true' ? true : (v == '0' || v == 'false' ? false : null)));

String formatBytes(int bytes) {
  if (bytes >= 1024 * 1024) return '${(bytes / (1024 * 1024)).toStringAsFixed(1)} MB';
  if (bytes >= 1024) return '${(bytes / 1024).toStringAsFixed(0)} KB';
  return '$bytes B';
}

String formatUptime(int seconds) {
  if (seconds < 60) return '${seconds}s';
  final m = seconds ~/ 60;
  final s = seconds % 60;
  if (m < 60) return '${m}m ${s}s';
  final h = m ~/ 60;
  return '${h}h ${m % 60}m';
}

String resetReasonLabel(int code) => switch (code) {
  1 => 'Power-on',
  2 => 'External pin',
  3 => 'Software',
  4 => 'Panic / crash',
  5 => 'Interrupt WDT',
  6 => 'Task WDT',
  7 => 'Watchdog',
  8 => 'Deep sleep',
  9 => 'Brownout',
  10 => 'SDIO',
  11 => 'USB',
  12 => 'JTAG',
  13 => 'eFuse',
  14 => 'Power glitch',
  15 => 'CPU lockup',
  _ => 'Unknown ($code)',
};
