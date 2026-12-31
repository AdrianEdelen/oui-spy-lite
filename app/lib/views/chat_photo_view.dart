// Talk > Chat, a conversation's photo: on its info page, any picture of the phone's photos, its
// camera's, or a file on a computer, cropped to the conversation's circle (moved and zoomed under
// it) and made small (chat_photo.dart); taken away again for its icon. A group's goes to its
// members (TalkChat.setPhoto); a direct message's stays on this device.
import 'dart:async';
import 'dart:math' as math;
import 'dart:typed_data';

import 'package:flutter/material.dart';

import '../data/chat_photo.dart';
import '../data/talk_chat.dart';
import '../main.dart' show BarPage, desktopApp;
import '../theme.dart';
import 'chat_thread_view.dart' show chatPicker;

/// A conversation's photo, on its info page: chosen, taken (a phone's camera), or taken away.
class ChatPhotoPick extends StatefulWidget {
  const ChatPhotoPick(this.c, {super.key});
  final ChatConv c;

  @override
  State<ChatPhotoPick> createState() => _ChatPhotoPickState();
}

class _ChatPhotoPickState extends State<ChatPhotoPick> {
  bool _busy = false;

  Future<void> _pick({required bool camera}) async {
    List<int>? raw;
    try {
      raw = await chatPicker(camera: camera);
    } catch (_) {
      raw = null;
    }
    if (raw == null || !mounted) return;
    final src = raw is Uint8List ? raw : Uint8List.fromList(raw);
    final jpg = await Navigator.of(context).push<Uint8List>(MaterialPageRoute(builder: (_) => ChatPhotoCropView(src)));
    if (jpg == null || !mounted) return;
    setState(() => _busy = true);
    try {
      await TalkChat.I.setPhoto(widget.c, jpg);
    } finally {
      if (mounted) setState(() => _busy = false);
    }
  }

  @override
  Widget build(BuildContext context) {
    final ch = TalkChat.I, c = widget.c, has = ch.photoOf(c) != null, up = ch.picUp;
    return Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        const SectionHead('Photo', icon: Ph.image),
        Padding(
          padding: const EdgeInsets.symmetric(horizontal: 16),
          child: Wrap(
            spacing: 8,
            runSpacing: 8,
            children: [
              Btn('Choose a photo', key: const ValueKey('chat-photo-pick'), icon: Ph.images, kind: BtnKind.ghost, onTap: _busy ? null : () => unawaited(_pick(camera: false))),
              if (!desktopApp)
                Btn('Take a photo', key: const ValueKey('chat-photo-camera'), icon: Ph.camera, kind: BtnKind.ghost, onTap: _busy ? null : () => unawaited(_pick(camera: true))),
              if (has)
                Btn('Remove photo', key: const ValueKey('chat-photo-remove'), icon: Ph.trash, color: C.red, kind: BtnKind.ghost, onTap: _busy ? null : () => unawaited(ch.removePhoto(c))),
            ],
          ),
        ),
        Padding(
          padding: const EdgeInsets.fromLTRB(18, 10, 18, 0),
          child: Text(
            _busy && up != null
                ? "Sending the photo to the group's members: ${(up * 100).round()}%"
                : c.group
                ? "The photo shows in place of the icon for every member: it goes to them in the group, sealed under its key, $chatPhotoSide pixels a side. Someone put in later gets it too."
                : 'A photo here is yours alone, as the name is: it never leaves this device.',
            key: const ValueKey('chat-photo-what'),
            style: T.meta.copyWith(height: 1.45, color: _busy ? C.accent : C.muted),
          ),
        ),
      ],
    );
  }
}

/// A picture cropped to a conversation's circle: moved under it with a drag, zoomed with a pinch
/// (a mouse's wheel or a trackpad on a computer), then made the photo (chatPhotoCrop). Pops with
/// the photo's JPEG, or with nothing.
class ChatPhotoCropView extends StatefulWidget {
  const ChatPhotoCropView(this.src, {super.key});
  final Uint8List src;

  @override
  State<ChatPhotoCropView> createState() => _ChatPhotoCropViewState();
}

class _ChatPhotoCropViewState extends State<ChatPhotoCropView> {
  final _tc = TransformationController();
  ChatPhotoSource? _img;
  bool _unread = false, _making = false;
  double _side = 0; // the circle's, set once the picture is open

  @override
  void initState() {
    super.initState();
    unawaited(_open());
  }

  Future<void> _open() async {
    final s = await chatPhotoOpen(widget.src);
    if (!mounted) {
      s?.dispose();
      return;
    }
    if (s == null) {
      setState(() => _unread = true);
      return;
    }
    final size = MediaQuery.sizeOf(context);
    final side = (math.min(size.width - 32, size.height - 220)).clamp(160.0, 420.0);
    final k = side / math.min(s.width, s.height);
    _tc.value = Matrix4.translationValues(-(s.width * k - side) / 2, -(s.height * k - side) / 2, 0);
    setState(() {
      _img = s;
      _side = side;
    });
  }

  @override
  void dispose() {
    _img?.dispose();
    _tc.dispose();
    super.dispose();
  }

  /// The square under the circle, in the picture's pixels: its corner and side.
  (int, int, int) _square(ChatPhotoSource s) {
    final k = _side / math.min(s.width, s.height);
    final inv = Matrix4.inverted(_tc.value);
    final a = MatrixUtils.transformPoint(inv, Offset.zero), b = MatrixUtils.transformPoint(inv, Offset(_side, _side));
    return ((a.dx / k).round(), (a.dy / k).round(), ((b.dx - a.dx) / k).round());
  }

  Future<void> _use() async {
    final s = _img;
    if (s == null || _making) return;
    setState(() => _making = true);
    final (x, y, d) = _square(s);
    final jpg = await chatPhotoCrop(s.rgba, s.width, s.height, x, y, d);
    if (!mounted) return;
    if (jpg == null) {
      setState(() {
        _making = false;
        _unread = true;
      });
      return;
    }
    Navigator.of(context).pop(jpg);
  }

  @override
  Widget build(BuildContext context) {
    final s = _img;
    return BarPage(
      title: 'Crop the photo',
      style: T.h2,
      actions: [
        TextButton(
          key: const ValueKey('chat-photo-use'),
          onPressed: s == null || _making ? null : () => unawaited(_use()),
          child: Text('Use photo', style: TextStyle(color: s == null || _making ? C.faint : C.accent, fontWeight: FontWeight.w600)),
        ),
      ],
      body: _unread
          ? Center(child: Text('That picture could not be read', key: const ValueKey('chat-photo-unread'), style: T.body))
          : s == null
          ? const Center(child: CircularProgressIndicator())
          : Center(
              child: SingleChildScrollView(
                child: Column(
                  mainAxisSize: MainAxisSize.min,
                  children: [
                    FittedBox(
                      fit: BoxFit.scaleDown,
                      child: SizedBox(
                        width: _side,
                        height: _side,
                        child: Stack(
                          children: [
                            InteractiveViewer(
                              key: const ValueKey('chat-photo-crop'),
                              transformationController: _tc,
                              constrained: false,
                              boundaryMargin: EdgeInsets.zero,
                              minScale: 1,
                              maxScale: math.max(1.0, math.min(chatPhotoZoomMax, math.min(s.width, s.height) / chatPhotoSide)),
                              child: SizedBox(
                                width: s.width * _side / math.min(s.width, s.height),
                                height: s.height * _side / math.min(s.width, s.height),
                                child: RawImage(image: s.image, fit: BoxFit.fill),
                              ),
                            ),
                            IgnorePointer(child: CustomPaint(size: Size(_side, _side), painter: const _Circle())),
                          ],
                        ),
                      ),
                    ),
                    Padding(
                      padding: const EdgeInsets.fromLTRB(24, 16, 24, 0),
                      child: Text(
                        desktopApp ? 'Drag to move it, scroll or pinch to zoom.' : 'Drag to move it, pinch to zoom.',
                        textAlign: TextAlign.center,
                        style: T.meta,
                      ),
                    ),
                  ],
                ),
              ),
            ),
    );
  }
}

/// The circle the photo is cropped to: the picture outside it dimmed, a plain line around it.
class _Circle extends CustomPainter {
  const _Circle();

  @override
  void paint(Canvas canvas, Size size) {
    final r = Offset.zero & size, ring = r.deflate(1);
    final outside = Path.combine(PathOperation.difference, Path()..addRect(r), Path()..addOval(ring));
    canvas.drawPath(outside, Paint()..color = C.bg.withValues(alpha: 0.62));
    canvas.drawOval(
      ring,
      Paint()
        ..style = PaintingStyle.stroke
        ..strokeWidth = 1.5
        ..color = C.text,
    );
  }

  @override
  bool shouldRepaint(_Circle old) => false;
}
