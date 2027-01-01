import 'dart:async';

import 'package:flutter/material.dart';

import '../data/blue_modes.dart';
import '../data/firmware.dart';
import '../data/local_mesh.dart';
import '../data/repo_firmware.dart';
import '../main.dart';
import '../theme.dart';
import 'common.dart';

/// Shared dialog for editing the GitHub firmware repository and optional private-repo PAT.
Future<bool> showRepoConfigDialog(BuildContext context) async {
  final currentRepo = await RepoFwService.I.getRepo();
  final currentTok = await RepoFwService.I.getToken();
  if (!context.mounted) return false;

  final repoCtrl = TextEditingController(text: currentRepo);
  final tokCtrl = TextEditingController();
  bool clearTok = false;
  String err = '';

  final saved = await showDialog<bool>(
    context: context,
    builder: (ctx) => StatefulBuilder(
      builder: (ctx, setDlg) => AlertDialog(
        title: const Text('GitHub Firmware Repo', style: TextStyle(fontFamily: sans, fontSize: 16, fontWeight: FontWeight.w600, color: C.text)),
        content: SingleChildScrollView(
          child: Column(
            mainAxisSize: MainAxisSize.min,
            crossAxisAlignment: CrossAxisAlignment.stretch,
            children: [
              const Text('Repository (owner/repo)', style: T.meta),
              const SizedBox(height: 4),
              TextField(
                controller: repoCtrl,
                autocorrect: false,
                decoration: const InputDecoration(hintText: liteDefaultRepo),
                style: T.code,
              ),
              const SizedBox(height: 14),
              const Text('Read-only GitHub token (optional, for private repos)', style: T.meta),
              const SizedBox(height: 4),
              TextField(
                controller: tokCtrl,
                obscureText: true,
                autocorrect: false,
                enableSuggestions: false,
                onChanged: (_) {
                  if (clearTok) setDlg(() => clearTok = false);
                },
                decoration: InputDecoration(
                  hintText: currentTok.isNotEmpty && !clearTok
                      ? 'Token saved (enter new to replace)'
                      : 'github_pat_...',
                ),
                style: T.code,
              ),
              const SizedBox(height: 6),
              Text(
                clearTok
                    ? 'Saved token will be removed when you save.'
                    : 'Stored in encrypted device storage and sent only to api.github.com.',
                style: T.meta.copyWith(color: clearTok ? C.amber : C.muted),
              ),
              if (err.isNotEmpty) ...[
                const SizedBox(height: 10),
                Text(err, style: T.meta.copyWith(color: C.red)),
              ],
            ],
          ),
        ),
        actions: [
          TextButton(
            onPressed: () => Navigator.of(ctx).pop(false),
            child: const Text('Cancel'),
          ),
          if (currentTok.isNotEmpty && !clearTok)
            TextButton(
              onPressed: () {
                tokCtrl.clear();
                setDlg(() => clearTok = true);
              },
              child: const Text('Clear token', style: TextStyle(color: C.amber)),
            ),
          TextButton(
            onPressed: () async {
              try {
                final repoChanged = repoCtrl.text.trim() != currentRepo;
                await RepoFwService.I.setRepo(repoCtrl.text);
                if (clearTok) {
                  await RepoFwService.I.setToken('');
                } else if (tokCtrl.text.trim().isNotEmpty) {
                  await RepoFwService.I.setToken(tokCtrl.text);
                } else if (repoChanged) {
                  // RepoFwService.setRepo already clears the token when repo changes.
                }
                if (ctx.mounted) Navigator.of(ctx).pop(true);
              } catch (e) {
                setDlg(() => err = '$e');
              }
            },
            child: Text('Save', style: TextStyle(color: C.accent, fontWeight: FontWeight.w600)),
          ),
        ],
      ),
    ),
  );
  repoCtrl.dispose();
  tokCtrl.dispose();
  return saved == true;
}

/// Clean single-board firmware updater for OUI-SPY Lite.
class LiteFirmwareView extends StatefulWidget {
  const LiteFirmwareView({super.key});

  @override
  State<LiteFirmwareView> createState() => _LiteFirmwareViewState();
}

class _LiteFirmwareViewState extends State<LiteFirmwareView> {
  int _source = 0; // 0 GitHub Release, 1 Bundled, 2 Local file
  String _repo = liteDefaultRepo;
  FwChannel _channel = defaultFwChannel;
  RepoFwRelease? _latest;
  bool _checking = false;
  bool _downloading = false;
  int _dlGot = 0;
  int _dlTotal = 0;
  String _repoErr = '';

  FwImage? _cachedImg;
  Map<String, dynamic> _cachedMeta = const {};
  FwImage? _bundledImg;
  Map<String, dynamic> _bundledMeta = const {};
  String _bundledErr = '';
  FwImage? _localImg;
  String _localErr = '';

  bool _armed = false;
  bool _probing = false;
  bool _preparing = false;
  Timer? _armTimer;

  @override
  void initState() {
    super.initState();
    _init();
  }

  @override
  void dispose() {
    _armTimer?.cancel();
    super.dispose();
  }

  Future<void> _init() async {
    if (Board.I.attached) {
      unawaited(Board.I.send('status'));
      if (Board.I.nodeId.isEmpty) {
        unawaited(Board.I.probe());
      }
    }
    final repo = await RepoFwService.I.getRepo();
    final ch = await RepoFwService.I.getChannel();
    final cached = await RepoFwService.I.loadCached();
    final bMap = await fwBundled();
    FwImage? bImg;
    String bErr = '';
    if (bMap.containsKey('ouispyblue')) {
      try {
        bImg = await fwLoadBundled('ouispyblue');
      } catch (e) {
        bErr = '$e';
      }
    }
    if (!mounted) return;
    setState(() {
      _repo = repo;
      _channel = ch;
      _cachedImg = cached?.img;
      _cachedMeta = cached?.meta ?? const {};
      _bundledImg = bImg;
      _bundledMeta = bMap['ouispyblue'] ?? const {};
      _bundledErr = bErr;
      if (_cachedImg == null && _bundledImg != null) {
        _source = 1;
      }
    });
  }

  Future<void> _setChannel(FwChannel ch) async {
    if (ch == _channel) return;
    await RepoFwService.I.setChannel(ch);
    if (!mounted) return;
    setState(() {
      _channel = ch;
      _latest = null;
      _repoErr = '';
    });
  }

  Future<void> _refreshBoard() async {
    if (_probing || !Board.I.attached) return;
    setState(() => _probing = true);
    try {
      await Board.I.probe();
      if (Board.I.attached) await Board.I.send('status');
    } finally {
      if (mounted) setState(() => _probing = false);
    }
  }

  Future<void> _checkGithub() async {
    if (_checking) return;
    setState(() {
      _checking = true;
      _repoErr = '';
    });
    try {
      final repo = await RepoFwService.I.getRepo();
      final rel = await RepoFwService.I.checkLatest(channel: _channel);
      if (!mounted) return;
      setState(() {
        _repo = repo;
        _latest = rel;
        if (rel == null) _repoErr = 'No ${_channel.label.toLowerCase()} firmware release found in $repo.';
      });
    } catch (e) {
      if (!mounted) return;
      setState(() => _repoErr = '$e');
    } finally {
      if (mounted) setState(() => _checking = false);
    }
  }

  Future<void> _downloadLatest() async {
    final rel = _latest;
    if (rel == null || _downloading) return;
    setState(() {
      _downloading = true;
      _dlGot = 0;
      _dlTotal = rel.size ?? 0;
      _repoErr = '';
    });
    try {
      final img = await RepoFwService.I.downloadAndVerify(
        rel,
        onProgress: (got, total) {
          if (mounted) {
            setState(() {
              _dlGot = got;
              _dlTotal = total;
            });
          }
        },
      );
      final cached = await RepoFwService.I.loadCached();
      if (!mounted) return;
      setState(() {
        _cachedImg = img;
        _cachedMeta = cached?.meta ?? const {};
        _source = 0;
      });
      App.I.m.toast('Downloaded and verified ${rel.tag}');
    } catch (e) {
      if (!mounted) return;
      setState(() => _repoErr = '$e');
    } finally {
      if (mounted) setState(() => _downloading = false);
    }
  }

  Future<void> _pickLocalFile() async {
    final where = await askText(
      context,
      'Local firmware image',
      '',
      hint: '/path/to/ouispyblue-lite.bin',
    );
    if (where == null || where.trim().isEmpty) return;
    final path = where.trim();
    if (path.toLowerCase().startsWith('http://') || path.toLowerCase().startsWith('https://')) {
      setState(() => _localErr = 'URLs are not allowed here. Use GitHub Release above or a local .bin file path.');
      return;
    }
    setState(() => _localErr = '');
    try {
      final img = await fwLoad(path);
      if (img.chip != chipEsp32s3 || img.kind != ouispyBlueKind) {
        throw FwError('Image must be an ESP32-S3 ouispyblue firmware binary');
      }
      if (!mounted) return;
      setState(() {
        _localImg = img;
        _source = 2;
      });
    } catch (e) {
      if (!mounted) return;
      setState(() => _localErr = '$e');
    }
  }

  FwImage? get _selectedImg => switch (_source) {
    0 => _cachedImg,
    1 => _bundledImg,
    _ => _localImg,
  };

  String get _selectedLabel => switch (_source) {
    0 => _cachedMeta['tag'] != null
        ? '${RepoFwService.formatCachedTag(_cachedMeta)} (GitHub)'
        : 'GitHub Release',
    1 => 'Bundled Lite FW',
    _ => _localImg?.name ?? 'Local file',
  };

  String _selfId() {
    final link = App.I.link;
    if (link is LocalMesh && link.selfId.isNotEmpty) return link.selfId;
    return Board.I.nodeId;
  }

  Future<void> _onFlashTap() async {
    final b = Board.I;
    final img = _selectedImg;
    final id = _selfId();
    if (b.family == BoardFamily.legacyUnified) {
      App.I.m.toast('Flash ouispyblue-lite.bin over USB from a computer first');
      return;
    }
    if (img == null || id.isEmpty || _preparing) return;
    if (!_armed) {
      _armTimer?.cancel();
      setState(() => _armed = true);
      _armTimer = Timer(const Duration(seconds: 4), () {
        if (mounted) setState(() => _armed = false);
      });
      return;
    }
    _armTimer?.cancel();
    setState(() {
      _armed = false;
      _preparing = true;
    });
    try {
      final nodeFw = App.I.m.nodes[id]?.fw.trim() ?? '';
      if (nodeFw.isEmpty && b.attached) {
        await b.send('status');
        final deadline = DateTime.now().add(const Duration(milliseconds: 2500));
        while (mounted && (App.I.m.nodes[id]?.fw.trim().isEmpty ?? true) && DateTime.now().isBefore(deadline)) {
          await Future<void>.delayed(const Duration(milliseconds: 100));
        }
      }
    } finally {
      if (mounted) setState(() => _preparing = false);
    }
    if (!mounted) return;
    unawaited(FwRun.I.run([id], img: img));
  }

  @override
  Widget build(BuildContext context) {
    return ReconPage(
      title: 'Board Firmware',
      body: ListenableBuilder(
        listenable: Listenable.merge([App.I.m, Board.I, FwRun.I]),
        builder: (context, _) {
          final b = Board.I;
          final run = FwRun.I;
          final connected = b.attached;
          final legacy = connected && b.family == BoardFamily.legacyUnified;
          final via = b.viaLabel;
          final id = _selfId();
          final selected = _selectedImg;
          final cachedSha = '${_cachedMeta['sha256'] ?? ''}'.toLowerCase();
          final latestMatchesCache = _latest != null && cachedSha == _latest!.sha256.toLowerCase();
          final canFlash = connected && !legacy && id.isNotEmpty && selected != null && !run.running && !_preparing;
          final blockedReason = !connected
              ? 'Connect your OUI-SPY via Bluetooth or USB in Settings first.'
              : legacy
              ? 'Legacy Unified Blue cannot flash in-app — do a one-time USB flash from a computer.'
              : id.isEmpty
              ? 'Waiting for board node ID — tap Refresh Board Status above.'
              : selected == null
              ? 'Download a GitHub release or switch to Bundled above.'
              : '';

          return ListView(
            padding: const EdgeInsets.only(bottom: 32),
            children: [
              // ---- Connected Board ----
              Group(
                title: 'Connected Board',
                children: [
                  Padding(
                    padding: const EdgeInsets.all(14),
                    child: Column(
                      crossAxisAlignment: CrossAxisAlignment.start,
                      children: [
                        Row(
                          children: [
                            Expanded(
                              child: Text(
                                connected ? 'OUI-SPY ($via)' : 'No board connected',
                                style: const TextStyle(fontFamily: sans, fontSize: 15, fontWeight: FontWeight.w600, color: C.text),
                              ),
                            ),
                            if (connected)
                              Tag(b.hasLiteFw ? 'Lite FW' : (legacy ? 'Legacy FW' : 'Stock FW'), color: b.hasLiteFw ? C.green : C.amber),
                          ],
                        ),
                        const SizedBox(height: 4),
                        Text(
                          connected
                              ? (b.firmware.isNotEmpty ? b.firmware : 'Waiting for version string...')
                              : 'Connect over Bluetooth or USB in Settings before flashing.',
                          style: T.meta,
                        ),
                        if (id.isNotEmpty) ...[
                          const SizedBox(height: 2),
                          Text('Node ID: $id', style: T.code.copyWith(fontSize: 11.5, color: C.muted)),
                        ],
                        if (legacy) ...[
                          const SizedBox(height: 10),
                          Text(
                            'Legacy Unified Blue firmware detected. In-app flashing requires ouispyblue — flash ouispyblue-lite.bin once via USB from a computer (esptool), and all future updates will work right in this app.',
                            style: T.meta.copyWith(color: C.amber),
                          ),
                        ] else if (connected && (id.isEmpty || b.firmware.isEmpty)) ...[
                          const SizedBox(height: 10),
                          Btn(
                            _probing ? 'Refreshing...' : 'Refresh Board Status',
                            icon: Ph.arrowsClockwise,
                            kind: BtnKind.ghost,
                            expand: true,
                            onTap: _probing ? null : _refreshBoard,
                          ),
                        ],
                      ],
                    ),
                  ),
                ],
              ),

              // ---- GitHub Releases ----
              Group(
                title: 'GitHub Releases',
                children: [
                  Padding(
                    padding: const EdgeInsets.all(14),
                    child: Column(
                      crossAxisAlignment: CrossAxisAlignment.stretch,
                      children: [
                        Row(
                          children: [
                            Expanded(child: Text(_repo, style: T.code.copyWith(fontSize: 12.5, color: C.text))),
                            TextButton(
                              onPressed: () async {
                                if (await showRepoConfigDialog(context)) {
                                  final r = await RepoFwService.I.getRepo();
                                  if (mounted) setState(() => _repo = r);
                                }
                              },
                              child: Text('Configure', style: TextStyle(fontFamily: sans, fontSize: 12, color: C.accent)),
                            ),
                          ],
                        ),
                        const SizedBox(height: 8),
                        Seg<FwChannel>(
                          value: _channel,
                          off: _checking || _downloading
                              ? const {FwChannel.stable, FwChannel.experimental}
                              : const {},
                          onChanged: (ch) {
                            if (_checking || _downloading) return;
                            unawaited(_setChannel(ch));
                          },
                          items: const [
                            (FwChannel.stable, 'Stable'),
                            (FwChannel.experimental, 'Experimental'),
                          ],
                        ),
                        const SizedBox(height: 8),
                        Btn(
                          _checking ? 'Checking...' : 'Check GitHub',
                          icon: Ph.arrowsClockwise,
                          expand: true,
                          onTap: _checking || _downloading ? null : _checkGithub,
                        ),
                        if (_repoErr.isNotEmpty) ...[
                          const SizedBox(height: 10),
                          Text(_repoErr, style: T.meta.copyWith(color: C.red)),
                          if (_repoErr.contains('private') || _repoErr.contains('401')) ...[
                            const SizedBox(height: 8),
                            Btn(
                              'Set GitHub Token',
                              icon: Ph.key,
                              kind: BtnKind.ghost,
                              expand: true,
                              onTap: () async {
                                if (await showRepoConfigDialog(context)) await _checkGithub();
                              },
                            ),
                          ],
                        ],
                        if (_latest != null) ...[
                          const SizedBox(height: 12),
                          const Divider(color: C.line),
                          const SizedBox(height: 10),
                          Row(
                            children: [
                              Expanded(
                                child: Text(
                                  'Latest: ${_latest!.tag}',
                                  style: const TextStyle(fontFamily: sans, fontSize: 14, fontWeight: FontWeight.w600, color: C.text),
                                ),
                              ),
                              if (_latest!.isPrerelease || _latest!.channel == 'experimental') ...[
                                Tag('Experimental', color: C.amber),
                                if (latestMatchesCache) const SizedBox(width: 6),
                              ],
                              if (latestMatchesCache) Tag('Ready offline', color: C.green),
                            ],
                          ),
                          const SizedBox(height: 2),
                          Text(
                            [
                              if (_latest!.commit.isNotEmpty) _latest!.commit,
                              if (_latest!.build.isNotEmpty) _latest!.build,
                              if (_latest!.size != null) '${(_latest!.size! / 1024).round()} KB',
                              'sha256 ${_latest!.sha256.substring(0, 12)}',
                            ].join(' · '),
                            style: T.meta,
                          ),
                          if (!latestMatchesCache) ...[
                            const SizedBox(height: 10),
                            Btn(
                              _downloading
                                  ? 'Downloading ${_dlTotal > 0 ? '${(_dlGot * 100 ~/ _dlTotal)}%' : '...'}'
                                  : 'Download & Verify',
                              icon: Ph.downloadSimple,
                              kind: BtnKind.filled,
                              expand: true,
                              onTap: _downloading ? null : _downloadLatest,
                            ),
                          ],
                          if (_latest!.appApkName != null) ...[
                            const SizedBox(height: 8),
                            Text('Matching app APK on release: ${_latest!.appApkName}', style: T.meta),
                          ],
                        ],
                      ],
                    ),
                  ),
                ],
              ),

              // ---- Source picker ----
              SectionHead('Firmware Source'),
              Padding(
                padding: const EdgeInsets.fromLTRB(16, 0, 16, 8),
                child: Seg<int>(
                  value: _source,
                  onChanged: (v) => setState(() {
                    _source = v;
                    _armed = false;
                  }),
                  items: const [
                    (0, 'GitHub'),
                    (1, 'Bundled'),
                    (2, 'Local file'),
                  ],
                ),
              ),
              Panel(
                child: switch (_source) {
                  0 => _cachedImg == null
                      ? const Text('No GitHub release downloaded yet. Tap Check GitHub above, or switch to Bundled.', style: T.meta)
                      : _imgSummary(
                          RepoFwService.formatCachedTag(_cachedMeta).isNotEmpty
                              ? RepoFwService.formatCachedTag(_cachedMeta)
                              : 'GitHub Release',
                          _cachedImg!,
                        ),
                  1 => _bundledImg == null
                      ? Column(
                          crossAxisAlignment: CrossAxisAlignment.start,
                          children: [
                            const Text('No bundled firmware image found in app assets.', style: T.meta),
                            if (_bundledErr.isNotEmpty) ...[
                              const SizedBox(height: 6),
                              Text(_bundledErr, style: T.meta.copyWith(color: C.red)),
                            ],
                          ],
                        )
                      : _imgSummary('${_bundledMeta['tag'] ?? 'Bundled ouispyblue'}', _bundledImg!),
                  _ => Column(
                      crossAxisAlignment: CrossAxisAlignment.stretch,
                      children: [
                        if (_localImg != null) ...[
                          _imgSummary(_localImg!.name, _localImg!),
                          const SizedBox(height: 10),
                        ],
                        Btn('Choose .bin path or URL', icon: Ph.folderOpen, expand: true, onTap: _pickLocalFile),
                        if (_localErr.isNotEmpty) ...[
                          const SizedBox(height: 8),
                          Text(_localErr, style: T.meta.copyWith(color: C.red)),
                        ],
                      ],
                    ),
                },
              ),

              // ---- Active flash progress ----
              if (run.running || run.steps.isNotEmpty) ...[
                SectionHead('Progress'),
                Panel(
                  child: Column(
                    crossAxisAlignment: CrossAxisAlignment.stretch,
                    children: [
                      for (final step in run.steps.values) ...[
                        Row(
                          children: [
                            Expanded(
                              child: Text(
                                step.title.isEmpty ? step.state : step.title,
                                style: const TextStyle(fontFamily: sans, fontSize: 13.5, fontWeight: FontWeight.w600, color: C.text),
                              ),
                            ),
                            if (step.pct != null) Text('${step.pct}%', style: T.code),
                          ],
                        ),
                        const SizedBox(height: 6),
                        LinearProgressIndicator(value: step.pct == null ? null : (step.pct! / 100.0).clamp(0.0, 1.0)),
                        if (step.detail.isNotEmpty) ...[
                          const SizedBox(height: 4),
                          Text(step.detail, style: T.meta),
                        ],
                      ],
                      if (run.error.isNotEmpty) ...[
                        const SizedBox(height: 6),
                        Text(run.error, style: T.meta.copyWith(color: C.red)),
                      ],
                    ],
                  ),
                ),
              ],

              if (!canFlash && !run.running && blockedReason.isNotEmpty)
                Padding(
                  padding: const EdgeInsets.fromLTRB(20, 12, 20, 0),
                  child: Text(
                    blockedReason,
                    style: T.meta.copyWith(color: legacy ? C.amber : C.muted),
                  ),
                ),

              Padding(
                padding: const EdgeInsets.fromLTRB(16, 10, 16, 0),
                child: run.running
                    ? Btn('Stop Update', icon: Ph.stop, color: C.red, expand: true, onTap: run.abort)
                    : Btn(
                        _preparing
                            ? 'Checking board status...'
                            : _armed
                            ? 'Tap again to flash $_selectedLabel'
                            : 'Flash $_selectedLabel to OUI-SPY',
                        icon: Ph.lightning,
                        color: _armed ? C.red : C.accent,
                        kind: _armed ? BtnKind.filled : BtnKind.tonal,
                        expand: true,
                        onTap: canFlash ? () => unawaited(_onFlashTap()) : null,
                      ),
              ),
              const Padding(
                padding: EdgeInsets.fromLTRB(20, 10, 20, 0),
                child: Text(
                  'GitHub releases and bundled images are checked against SHA-256 and firmware headers (ESP32-S3, ouispyblue). Local files are checked by firmware header only. Keep the board powered while it restarts.',
                  style: T.meta,
                ),
              ),
            ],
          );
        },
      ),
    );
  }

  Widget _imgSummary(String title, FwImage img) => Column(
    crossAxisAlignment: CrossAxisAlignment.start,
    children: [
      Text(title, style: const TextStyle(fontFamily: sans, fontSize: 14, fontWeight: FontWeight.w600, color: C.text)),
      const SizedBox(height: 2),
      Text('${img.build} · ${(img.size / 1024).round()} KB · sha256 ${img.sha256.substring(0, 12)}', style: T.meta),
    ],
  );
}
