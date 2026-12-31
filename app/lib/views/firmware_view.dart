// FIRMWARE: reflash any node over the mesh (the dashboard's firmware box and fleet update,
// the Tab5's FIRMWARE chips). An image is a library build on the dashboard (by kind) or a
// .bin on the phone (a path, a URL, or a file in the app's firmware folder). It is staged
// once on the board that sends it (the board on the phone's link, or the dashboard's home),
// then each selected remote gets it in turn and that board installs it last. Each node's row
// says the step it is on, with a moving bar and a line under it (FwStepView). Every install
// is tap to arm, tap again within 4 s, as on the Tab5.
import 'dart:async';

import 'package:flutter/foundation.dart';
import 'package:flutter/material.dart';

import '../data/car_screen.dart' show CarScreen;
import '../data/dashboard.dart';
import '../data/desk.dart' show theMachine, thisMachine;
import '../data/firmware.dart';
import '../data/local_mesh.dart';
import '../data/model.dart';
import '../data/usb_link.dart' show boardLinks;
import '../main.dart';
import '../theme.dart';
import 'common.dart';

class FirmwareView extends StatefulWidget {
  /// [node]: this node only (its page's Firmware); null: the fleet update.
  const FirmwareView({super.key, this.node});
  final String? node;
  @override
  State<FirmwareView> createState() => _FirmwareViewState();
}

class _FirmwareViewState extends State<FirmwareView> {
  int mode = 0; // 0 built into the app, 1 the dashboard's library, 2 a .bin file
  bool get fromFile => mode != 1; // an image the phone holds (built in or a file)
  Map<String, Map<String, dynamic>> bundled = {};
  String? bkind; // the built-in image picked
  Map<String, Map<String, dynamic>> lib = {};
  bool libRead = false;
  String? kind; // the library build picked
  FwImage? img;
  String loading = '', loadErr = '';
  List<String> files = [];
  final sel = <String>{};
  String? armed; // what the next tap installs
  Timer? _arm;

  bool get usb => App.I.link is LocalMesh;

  @override
  void initState() {
    super.initState();
    if (widget.node != null) {
      sel.add(widget.node!);
      // its build says its board: without it nothing may go on, so ask for it now
      final n = App.I.m.nodes[widget.node!];
      if (n != null && n.fw.trim().isEmpty && n.online) _readStatus(n.id);
    }
    fwBundled().then((b) {
      if (mounted) setState(() => bundled = b);
    });
    // the Recon on the link: what it runs, read again as the page opens
    final l = App.I.link;
    if (l is LocalMesh) ReconFw.I.check(l).catchError((_) {});
    _readLib();
    _readFiles();
  }

  @override
  void dispose() {
    _arm?.cancel();
    super.dispose();
  }

  final _asked = <String>{};

  /// Asks [id] for its status (and with it its build), once per node per page.
  void _readStatus(String id, {bool again = false}) {
    if (!_asked.add(id) && !again) return;
    App.I.link.nodeCmd(id, 'status').catchError((_) => null);
  }

  Future<void> _readLib() async {
    final l = App.I.link;
    if (l is! Dashboard) {
      setState(() => libRead = true);
      return;
    }
    final r = await fwLibrary(l);
    if (!mounted) return;
    setState(() {
      lib = r;
      libRead = true;
      final n = widget.node == null ? null : App.I.m.nodes[widget.node!];
      if (n != null && r.containsKey(nodeKindOf(n.fw))) kind ??= nodeKindOf(n.fw);
    });
  }

  Future<void> _readFiles() async {
    final f = await fwFiles();
    if (mounted) setState(() => files = [for (final x in f) x.path]);
  }

  Future<void> _load(String where) async {
    setState(() {
      loading = where;
      loadErr = '';
    });
    try {
      final i = await fwLoad(where);
      if (mounted) setState(() => img = i);
    } catch (e) {
      if (mounted) setState(() => loadErr = '$e');
    } finally {
      if (mounted) setState(() => loading = '');
    }
  }

  /// Tap to arm [what], tap again within 4 s to go.
  bool _tap(String what) {
    if (armed == what) {
      _arm?.cancel();
      setState(() => armed = null);
      return true;
    }
    _arm?.cancel();
    setState(() => armed = what);
    _arm = Timer(const Duration(seconds: 4), () {
      if (mounted) setState(() => armed = null);
    });
    return false;
  }

  String? get _kindNow => fromFile ? img?.kind : kind;

  /// Why the picked image can't go on [n] (wrong board), or null.
  String? _misfit(FleetNode n) {
    if (fromFile) return img == null ? null : imageError(img!, n);
    return kind == null ? null : boardError(kind!, n.fw, n.id);
  }

  void _go() {
    final ids = sel.toList();
    if (ids.isEmpty) return;
    if (!_tap('go')) return;
    FwRun.I.run(ids, kind: fromFile ? null : kind, img: fromFile ? img : null);
  }

  @override
  Widget build(BuildContext context) {
    final m = App.I.m;
    final run = FwRun.I;
    return ReconPage(
      title: widget.node == null ? 'FIRMWARE' : 'FIRMWARE · ${m.nodeName(widget.node!)}',
      body: ListenableBuilder(
        listenable: Listenable.merge([m, run, ReconFw.I]),
        builder: (context, _) {
          // the library is the dashboard's: on the home's USB the picker falls back to built in
          if (usb && mode == 1) {
            mode = 0;
            kind = null;
            armed = null;
          }
          final nodes = m.nodes.values.toList()..sort((a, b) => a.isHome != b.isHome ? (a.isHome ? 1 : -1) : a.label.compareTo(b.label));
          final shown = widget.node == null ? nodes : nodes.where((n) => n.id == widget.node).toList();
          final ready = fromFile ? img != null : kind != null;
          final bad = [
            for (final n in shown)
              if (sel.contains(n.id) && _misfit(n) != null) _misfit(n)!,
          ];
          return ListView(
            padding: const EdgeInsets.only(bottom: 30),
            children: [
              if (run.running || run.steps.isNotEmpty) _runPanel(run),
              ..._recon(run),
              SectionHead('Image', trailing: Text(usb ? 'over $theMachine\'s link' : 'via the dashboard', style: T.meta)),
              Padding(
                padding: const EdgeInsets.fromLTRB(16, 0, 16, 8),
                child: Seg<int>(
                  items: [(0, 'Built in'), if (!usb) (1, 'Dashboard'), (2, 'A .bin file')],
                  value: mode,
                  onChanged: (v) => setState(() {
                    mode = v;
                    img = null;
                    bkind = null;
                    armed = null;
                  }),
                ),
              ),
              if (mode == 0) ..._builtIn(shown) else if (mode == 1) ..._library(shown) else ..._file(),
              SectionHead(widget.node == null ? 'Nodes' : 'Node', trailing: widget.node == null ? Text('${sel.length} picked', style: T.meta) : null),
              if (shown.isEmpty) Panel(child: Text('No nodes in the fleet yet.', style: T.meta)),
              if (shown.isNotEmpty) Group(children: [for (final n in shown) _nodeRow(n, run)]),
              if (bad.isNotEmpty)
                Panel(
                  edge: C.red,
                  child: Text(bad.join('\n'), style: T.body.copyWith(color: C.red)),
                ),
              ?_noHome(run),
              Padding(
                padding: const EdgeInsets.fromLTRB(16, 10, 16, 0),
                child: run.running
                    ? Btn('Stop the update', icon: Ph.stop, color: C.red, expand: true, onTap: run.abort)
                    : Btn(
                        armed == 'go' ? 'Tap again to install on ${sel.length}' : _goLabel(shown),
                        icon: Ph.lightning,
                        color: armed == 'go' ? C.red : C.accent,
                        kind: armed == 'go' ? BtnKind.filled : BtnKind.tonal,
                        expand: true,
                        onTap: ready && sel.isNotEmpty && bad.isEmpty && sel.every((id) => m.nodes[id]?.online == true) ? _go : null,
                      ),
              ),
              Padding(
                padding: const EdgeInsets.fromLTRB(20, 10, 20, 0),
                child: Text(
                  usb
                      ? 'It is staged once on the board on $theMachine\'s link ($boardLinks, home or not), then sent over the mesh to one node at a time; '
                            'that board installs it last when it is picked. Each node restarts into the new build when it has it, and keeps it once it hears '
                            'the fleet\'s home within 3 minutes (a Recon: or its own console); without one it goes back to its old build. '
                            'Each row says its step, and the new build is confirmed from the node\'s own status. '
                            'Stop aborts the transfer in flight and stops waiting on the builds being confirmed.'
                      : 'It is staged on the home once, then sent over the mesh to one node at a time; the home installs it last. '
                            'Each node restarts into the new build when it has it. Stop finishes the node in flight.',
                  style: T.meta,
                ),
              ),
            ],
          );
        },
      ),
    );
  }

  String _goLabel(List<FleetNode> shown) {
    final k = _kindNow;
    if (k == null) return fromFile ? 'Load an image first' : 'Pick a build first';
    if (widget.node != null && shown.isNotEmpty) {
      final n = shown.first;
      return nodeKindOf(n.fw) == k ? 'Update with ${fwNames[k] ?? k}' : 'Turn into ${fwNames[k] ?? k}';
    }
    return 'Update ${sel.length} selected';
  }

  // a build's line under its name: what it does, then its board, build and size
  Widget _about(String k, String meta) => Column(
    crossAxisAlignment: CrossAxisAlignment.start,
    children: [
      if (fwAbout[k] != null) Text(fwAbout[k]!, style: T.meta.copyWith(color: C.soft)),
      Text(meta, style: T.meta),
    ],
  );

  // ---- built into the app

  List<Widget> _builtIn(List<FleetNode> shown) {
    if (bundled.isEmpty) return [Panel(child: Text('This build of the app has no firmware inside it.', style: T.meta))];
    final one = widget.node == null || shown.isEmpty ? null : shown.first;
    final kinds = fwKinds.where((k) => one == null || one.fw.isEmpty || boardFamily(k) == boardFamily(nodeKindOf(one.fw))).toList();
    return [
      Group(
        children: [
          for (final k in kinds)
            Tile(
              icon: bkind == k ? Ph.checkCircle : Ph.circle,
              color: bundled[k] == null ? C.faint : (bkind == k ? C.accent : C.muted),
              title: fwNames[k] ?? k,
              titleColor: bundled[k] == null ? C.faint : null,
              subtitle: _about(
                k,
                bundled[k] == null
                    ? fwNotBuiltIn(k)
                    : loading == k
                    ? 'loading'
                    : '${boardOf(k)}  ·  build ${bundled[k]!['build'] ?? '?'}  ·  ${(((bundled[k]!['size'] as num?) ?? 0) / 1024).round()} KB',
              ),
              trailing: one != null && nodeKindOf(one.fw) == k ? const Tag('Runs now', color: C.green) : const SizedBox.shrink(),
              onTap: bundled[k] == null
                  ? null
                  : () async {
                      setState(() {
                        bkind = k;
                        img = null;
                        armed = null;
                        loading = k;
                        loadErr = '';
                      });
                      try {
                        final i = await fwLoadBundled(k);
                        if (mounted && bkind == k) setState(() => img = i);
                      } catch (e) {
                        if (mounted) setState(() => loadErr = '$e');
                      } finally {
                        if (mounted) setState(() => loading = '');
                      }
                    },
            ),
        ],
      ),
      if (loadErr.isNotEmpty)
        Panel(
          edge: C.red,
          child: Text(loadErr, style: T.body.copyWith(color: C.red)),
        ),
    ];
  }

  // ---- the library on the dashboard

  List<Widget> _library(List<FleetNode> shown) {
    if (usb) {
      return [
        Panel(
          child: Text(
            "The library lives on the dashboard. On a node's USB, pick a .bin on $theMachine instead "
            '(or connect to the dashboard to install a library build).',
            style: T.meta,
          ),
        ),
      ];
    }
    if (!libRead) return [const Panel(child: LinearProgressIndicator())];
    if (lib.isEmpty) return [Panel(child: Text('No builds in the dashboard\'s checkout (pio run -e <env> there first).', style: T.meta))];
    // one node: only its board's builds, like the Tab5's chips
    final one = widget.node == null || shown.isEmpty ? null : shown.first;
    final kinds = fwKinds.where((k) => one == null || one.fw.isEmpty || boardFamily(k) == boardFamily(nodeKindOf(one.fw))).toList();
    return [
      Group(
        children: [
          for (final k in kinds)
            Tile(
              icon: kind == k ? Ph.checkCircle : Ph.circle,
              color: lib[k] == null ? C.faint : (kind == k ? C.accent : C.muted),
              title: fwNames[k] ?? k,
              titleColor: lib[k] == null ? C.faint : null,
              subtitle: _about(k, lib[k] == null ? 'not built' : '${boardOf(k)}  ·  build ${lib[k]!['build'] ?? '?'}  ·  ${(((lib[k]!['size'] as num?) ?? 0) / 1024).round()} KB'),
              trailing: one != null && nodeKindOf(one.fw) == k ? const Tag('Runs now', color: C.green) : const SizedBox.shrink(),
              onTap: lib[k] == null
                  ? null
                  : () => setState(() {
                      kind = k;
                      armed = null;
                    }),
            ),
        ],
      ),
    ];
  }

  // ---- a .bin on the phone

  List<Widget> _file() {
    final i = img;
    return [
      Group(
        children: [
          Tile(
            icon: Ph.folderOpen,
            color: C.accent,
            title: 'Path or URL',
            subtitle: Text('A file on $thisMachine, or http(s)://.../firmware.bin', style: T.meta),
            onTap: () async {
              final hint = await fwPathHint();
              if (!mounted) return;
              final v = await askText(context, 'Firmware image', loading.isNotEmpty ? loading : (i != null ? '' : hint), hint: '/path/firmware.bin or https://...');
              if (v != null && v.isNotEmpty) _load(v);
            },
          ),
          for (final f in files.take(8))
            Tile(
              icon: Ph.fileArrowUp,
              color: C.violet,
              title: f.split('/').last,
              subtitle: Text(f, maxLines: CarScreen.I.on ? null : 1, overflow: CarScreen.I.on ? null : TextOverflow.ellipsis, style: T.code.copyWith(fontSize: 11)),
              onTap: () => _load(f),
            ),
          FutureBuilder(
            future: fwFolders(),
            builder: (context, s) => Padding(
              padding: const EdgeInsets.fromLTRB(16, 10, 16, 12),
              child: Text(
                defaultTargetPlatform == TargetPlatform.iOS
                    ? 'A .bin put in the Files app under On My iPhone, OUI-SPY Recon, firmware is listed here.'
                    : 'Files in ${s.data == null ? 'the app\'s firmware folder' : s.data!.map((d) => d.path).join(', ')} are listed here.',
                style: T.meta.copyWith(fontSize: 11.5),
              ),
            ),
          ),
        ],
      ),
      if (loading.isNotEmpty) const Panel(child: LinearProgressIndicator()),
      if (loadErr.isNotEmpty)
        Panel(
          edge: C.red,
          child: Text(loadErr, style: T.body.copyWith(color: C.red)),
        ),
      if (i != null)
        Group(
          title: 'Loaded',
          edge: C.accent,
          children: [
            KV('File', i.name, monoValue: true),
            KV('Firmware', '${fwNames[i.kind] ?? i.kind}  (${boardOf(i.kind)})'),
            KV('Build', i.build.isNotEmpty ? i.build : '${i.date} ${i.time}', monoValue: true),
            KV('Chip', i.chip == chipEsp32s3 ? 'ESP32-S3 (id ${i.chip})' : 'id ${i.chip}', color: i.chip == chipEsp32s3 ? C.green : C.red),
            KV('Size', '${(i.size / 1024).round()} KB  ·  ${(i.size + fwChunk - 1) ~/ fwChunk} lines'),
            KV('SHA-256', i.sha256, monoValue: true),
          ],
        ),
    ];
  }

  // ---- nodes

  /// The Recon on the phone's link: its S3 and its C5's two images, each against the build this
  /// app carries, with Update where it is behind (tap, then again).
  List<Widget> _recon(FwRun run) {
    final r = ReconFw.I, l = App.I.link;
    if (l is! LocalMesh || r.id.isEmpty || r.id != l.selfId) return const [];
    final n = App.I.m.nodes[r.id];
    final shas = FwRun.c5Shas(r.c5);
    String has(String k) {
      if (k == 'reconblue') return 'Runs ${n?.fw ?? '?'}';
      if (r.c5 == null) return "Its C5 did not answer";
      if (shas == null) return "Its C5 does not say which builds it holds (a scanner from before)";
      final x = shas[fwC5Slot[k]!];
      return x.isEmpty ? 'Slot ${fwC5Slot[k]} is empty' : 'Slot ${fwC5Slot[k]} holds build $x';
    }

    String ours(String k) {
      final b = bundled[k];
      if (b == null) return '';
      return k == 'reconblue' ? 'this app has ${b['build'] ?? '?'}' : 'this app has build ${b['elf'] ?? '?'}';
    }

    final rows = <Widget>[
      for (final k in const ['reconblue', 'reconrid', 'reconvrx'])
        if (bundled.containsKey(k))
          Tile(
            key: ValueKey('recon-fw-$k'),
            icon: k == 'reconblue' ? Ph.cpu : (k == 'reconrid' ? Ph.broadcast : Ph.videoCamera),
            color: r.behind.contains(k) ? C.amber : C.green,
            title: fwNames[k] ?? k,
            subtitle: Text('${has(k)} · ${ours(k)}', style: T.meta),
            trailing: !r.behind.contains(k)
                ? Text('CURRENT', style: T.label.copyWith(color: C.green))
                : Btn(
                    armed == 'recon-$k' ? 'Tap again' : 'Update',
                    key: ValueKey('recon-fw-go-$k'),
                    icon: Ph.lightning,
                    color: armed == 'recon-$k' ? C.red : C.amber,
                    kind: armed == 'recon-$k' ? BtnKind.filled : BtnKind.tonal,
                    onTap: run.running
                        ? null
                        : () {
                            if (_tap('recon-$k')) FwRun.I.run([r.id], kind: k);
                          },
                  ),
          ),
    ];
    if (rows.isEmpty) return const [];
    return [
      SectionHead(
        'Your Recon',
        trailing: HeadKey(
          key: const ValueKey('recon-fw-check'),
          onTap: () => ReconFw.I.check(l).catchError((_) {}),
          child: Text(r.any ? '${r.behind.length} to update · check again' : 'all current · check again', style: T.meta.copyWith(color: r.any ? C.amber : C.muted)),
        ),
      ),
      Group(children: rows),
    ];
  }

  Widget _nodeRow(FleetNode n, FwRun run) {
    final s = run.steps[n.id];
    final ota = n.ota;
    final live = ota.isNotEmpty && const ['offered', 'sending'].contains(ota['state']);
    final build = fromFile ? (img?.build ?? '') : '${lib[kind]?['build'] ?? ''}';
    final current = fwIsCurrent(n.fw, build);
    final misfit = _misfit(n);
    // not in a run: the last update the node had, from its OTA line
    final pct = s == null && live ? (ota['pct'] as num?)?.toInt() : null;
    final status = s == null && ota.isNotEmpty ? 'last update ${ota['state'] ?? '-'} ${ota['pct'] ?? ''}%${'${ota['err'] ?? ''}'.isNotEmpty ? ' (${ota['err']})' : ''}' : '';
    final sc = ota['state'] == 'failed' ? C.red : C.muted;
    final can = n.online && !run.running && misfit == null;
    return Padding(
      padding: const EdgeInsets.fromLTRB(6, 6, 14, 10),
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.start,
        children: [
          Row(
            children: [
              if (widget.node == null)
                Checkbox(value: sel.contains(n.id), onChanged: can || sel.contains(n.id) ? (v) => setState(() => v == true ? sel.add(n.id) : sel.remove(n.id)) : null)
              else
                const SizedBox(width: 10),
              Expanded(
                child: Column(
                  crossAxisAlignment: CrossAxisAlignment.start,
                  children: [
                    Row(
                      children: [
                        Dot(n.online ? C.green : C.red, size: 7),
                        const SizedBox(width: 6),
                        Flexible(child: Text(n.label, style: T.row)),
                        if (n.isHome) ...[const SizedBox(width: 8), Tag('Home', color: C.accent)],
                      ],
                    ),
                    const SizedBox(height: 3),
                    Row(
                      children: [
                        Flexible(child: Text('${n.id}  ${n.fw.isEmpty ? 'build unknown' : n.fw}', style: T.code)),
                        const SizedBox(width: 8),
                        if (build.isNotEmpty && n.fw.isNotEmpty) Tag(current ? 'Current' : 'Older', color: current ? C.green : C.amber),
                        if (misfit != null) ...[const SizedBox(width: 6), Tag(n.fw.trim().isEmpty ? 'Build unknown' : 'Other board', color: n.fw.trim().isEmpty ? C.amber : C.red)],
                      ],
                    ),
                    if (n.fw.trim().isEmpty && n.online && !run.running)
                      Align(
                        alignment: Alignment.centerLeft,
                        child: TextButton.icon(
                          style: TextButton.styleFrom(padding: EdgeInsets.zero, visualDensity: VisualDensity.compact),
                          icon: const Icon(Ph.arrowsClockwise, size: 15, color: C.green),
                          label: Text('Read its status', style: T.meta.copyWith(color: C.green)),
                          onPressed: () => _readStatus(n.id, again: true),
                        ),
                      ),
                  ],
                ),
              ),
            ],
          ),
          if (s != null)
            Padding(
              padding: EdgeInsets.only(left: widget.node == null ? 12 : 10),
              child: FwStepView(s),
            )
          else ...[
            if (pct != null) ...[
              const SizedBox(height: 8),
              Padding(
                padding: EdgeInsets.only(left: widget.node == null ? 12 : 10),
                child: ClipRRect(
                  borderRadius: BorderRadius.circular(2),
                  child: LinearProgressIndicator(value: pct.clamp(0, 100) / 100, minHeight: 4),
                ),
              ),
            ],
            if (status.isNotEmpty)
              Padding(
                padding: EdgeInsets.only(left: widget.node == null ? 12 : 10, top: 5),
                child: Text('${pct != null ? '$pct%  ' : ''}$status', style: T.meta.copyWith(color: sc)),
              ),
          ],
        ],
      ),
    );
  }

  Widget _runPanel(FwRun run) {
    final bad = run.error.isNotEmpty || run.steps.values.any((s) => s.state == 'failed');
    final c = run.running ? C.accent : (bad ? C.red : (run.steps.values.any((s) => s.state == 'unconfirmed' || s.state == 'skipped') ? C.amber : C.green));
    final name = App.I.m.nodeName(run.hub).toUpperCase();
    // the board it is staged on, by name: the board on the phone's link is not always the home
    final board = run.via.isEmpty ? 'HOME $name' : (run.hubHome ? '$name (HOME)' : name);
    final head = switch (run.stage) {
      'probe' || 'upload' => 'UPLOAD TO $board OVER ${run.via.toUpperCase()}  ${run.stagePct}%',
      'check' => '$board CHECKS AND SAVES IT',
      'skipped' => 'ALREADY STAGED ON $board',
      'failed' => 'NOT STAGED ON $board',
      _ => 'STAGED ON $board  ${run.stagePct}%',
    };
    final spin = run.running && run.stage == 'check';
    return Panel(
      edge: c,
      margin: const EdgeInsets.fromLTRB(16, 8, 16, 0),
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.start,
        children: [
          Row(
            crossAxisAlignment: CrossAxisAlignment.start,
            children: [
              Padding(
                padding: const EdgeInsets.only(top: 5),
                child: Dot(c),
              ),
              const SizedBox(width: 8),
              Expanded(child: Text(run.running ? 'Updating: ${run.what}' : 'Last run: ${run.what}', style: T.row.copyWith(fontSize: 14))),
              const SizedBox(width: 8),
              Text(fwClock(run.elapsed), style: T.code.copyWith(color: run.running ? C.soft : C.muted)),
            ],
          ),
          const SizedBox(height: 8),
          Text(head, style: T.silk.copyWith(color: run.stage == 'failed' ? C.red : null)),
          const SizedBox(height: 4),
          ClipRRect(
            borderRadius: BorderRadius.circular(2),
            child: LinearProgressIndicator(value: spin ? null : run.stagePct.clamp(0, 100) / 100, minHeight: 4, color: run.stage == 'failed' ? C.red : null),
          ),
          if (run.stageDetail.isNotEmpty) ...[const SizedBox(height: 5), Text(run.stageDetail, style: T.meta)],
          if (run.error.isNotEmpty) ...[const SizedBox(height: 8), Text(run.error, style: T.meta.copyWith(color: C.red))],
        ],
      ),
    );
  }

  /// No home heard, and the board on the phone's link is not the home: a node that takes the
  /// update goes back to its old build 3 minutes after restarting. Said before the run, with
  /// the way out (that board made the home, which restarts it); the run is not held back.
  Widget? _noHome(FwRun run) {
    final l = App.I.link;
    if (l is! LocalMesh || run.running || !sel.any((id) => id != l.selfId)) return null;
    // mesh sensors keep a new build on hearing any node of their fleet (fwKeepsOnFleet): no home
    // needed for them
    if (sel.every((id) => id == l.selfId || (App.I.m.nodes[id]?.isSensor ?? false))) return null;
    final w = fwNoHome(App.I.m.nodes.values, l.selfId);
    if (w == null) return null;
    final name = App.I.m.nodeName(l.selfId);
    return Panel(
      edge: C.amber,
      margin: const EdgeInsets.fromLTRB(16, 4, 16, 6),
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.start,
        children: [
          Row(
            children: [
              const Icon(Ph.warning, size: 17, color: C.amber),
              const SizedBox(width: 8),
              Expanded(
                child: Text('No home heard', style: T.row.copyWith(color: C.amber)),
              ),
            ],
          ),
          const SizedBox(height: 6),
          Text(w, style: T.body),
          const SizedBox(height: 10),
          Btn(
            armed == 'home' ? 'Tap again: $name restarts as the home' : 'Make $name the home',
            icon: Ph.house,
            color: C.amber,
            kind: armed == 'home' ? BtnKind.filled : BtnKind.tonal,
            expand: true,
            onTap: () async {
              if (!_tap('home')) return;
              final err = await l.setSelfRole(home: true);
              App.I.m.toast(err ?? '$name restarts as the home');
            },
          ),
        ],
      ),
    );
  }
}

/// A node's step in a firmware run: which one (4 of 6) and its clock, a moving bar (one
/// with nothing to measure sweeps), and the line under it, wrapped, never cut; an error in
/// red, in the firmware's words.
class FwStepView extends StatelessWidget {
  const FwStepView(this.s, {super.key});
  final FwStep s;

  static Color colorOf(FwStep s) => switch (s.state) {
    'done' => C.green,
    'failed' => C.red,
    'unconfirmed' => C.amber,
    'skipped' || 'waiting' => C.muted,
    _ => C.accent,
  };

  String get _head {
    final at = s.step > 0 && s.steps > 0 ? 'STEP ${s.step} OF ${s.steps}' : '';
    final what = s.title.toUpperCase();
    return switch (s.state) {
      'waiting' => 'WAITING',
      'done' => 'DONE',
      'skipped' => 'SKIPPED',
      'failed' => [if (at.isNotEmpty) 'FAILED AT $at' else 'FAILED', if (what.isNotEmpty) what].join('  ·  '),
      'unconfirmed' => [if (at.isNotEmpty) 'NOT CONFIRMED AT $at' else 'NOT CONFIRMED', if (what.isNotEmpty) what].join('  ·  '),
      _ => [if (at.isNotEmpty) at, if (what.isNotEmpty) what else s.state.toUpperCase()].join('  ·  '),
    };
  }

  @override
  Widget build(BuildContext context) {
    final c = colorOf(s);
    final text = switch (s.state) {
      'failed' => C.red,
      'unconfirmed' => C.amber,
      'done' => C.green,
      'waiting' || 'skipped' => C.muted,
      _ => C.soft,
    };
    return Padding(
      padding: const EdgeInsets.only(top: 8),
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.start,
        children: [
          Row(
            crossAxisAlignment: CrossAxisAlignment.start,
            children: [
              Expanded(
                child: Text(_head, style: T.silk.copyWith(color: c, height: 1.35)),
              ),
              if (s.live) ...[const SizedBox(width: 10), Text(fwClock(s.elapsed), style: T.code.copyWith(color: c))],
            ],
          ),
          if (s.live) ...[
            const SizedBox(height: 5),
            ClipRRect(
              borderRadius: BorderRadius.circular(2),
              child: LinearProgressIndicator(value: s.pct == null ? null : s.pct!.clamp(0, 100) / 100, minHeight: 4, color: c),
            ),
          ],
          if (s.detail.isNotEmpty) ...[const SizedBox(height: 5), Text(s.detail, style: T.meta.copyWith(color: text, height: 1.35))],
        ],
      ),
    );
  }
}
