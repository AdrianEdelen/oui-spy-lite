// A picture for Talk > Chat: made small enough for the mesh. A picture goes over the air in
// pieces of 176 bytes, 128 at most (the firmware's chat_core.h: CHAT_PIC_MAX, 22528 bytes), each a
// sealed frame of its own; the fewer pieces, the sooner it is there. So the picture is decoded and
// encoded again as a small JPEG: its longer side a few hundred pixels, at the best quality that
// fits. Only its pixels go: nothing of the file it came from (the place a phone wrote into it, the
// camera, the time) is carried.
import 'dart:math' as math;
import 'dart:ui' as ui;

import 'package:flutter/foundation.dart';
import 'package:image/image.dart' as img;

/// A picture's most, in bytes (chat_core.h CHAT_PIC_MAX).
const chatPicMax = 22528;

/// A picture is made this small when it can be: about 100 pieces, ten seconds or so on the air.
const chatPicTarget = 18000;

/// The sizes tried, the longer side in pixels and the JPEG quality, the best first: a smaller
/// picture at a good quality reads better on a phone than a larger one full of blocks.
const chatPicSteps = [(512, 55), (480, 48), (400, 55), (400, 42), (320, 55), (320, 40), (256, 50), (256, 35), (192, 40), (160, 30)];

/// [src] (any picture the platform reads: JPEG, PNG, HEIC on a phone, ...) as a JPEG of
/// [chatPicTarget] bytes or fewer, else of [chatPicMax] or fewer; null when it cannot be read or
/// made small enough.
Future<Uint8List?> chatPicture(Uint8List src) async {
  ui.ImageDescriptor? desc;
  try {
    desc = await ui.ImageDescriptor.encoded(await ui.ImmutableBuffer.fromUint8List(src));
    final w0 = desc.width, h0 = desc.height;
    if (w0 <= 0 || h0 <= 0) return null;
    Uint8List? fallback;
    var lastSide = 0;
    (Uint8List, int, int)? rgba;
    for (final (side, q) in chatPicSteps) {
      if (side != lastSide) {
        lastSide = side;
        rgba = await _pixels(desc, w0, h0, side);
        if (rgba == null) return null;
      }
      final jpg = await compute(_jpeg, (rgba!.$1, rgba.$2, rgba.$3, q));
      if (jpg.length <= chatPicTarget) return jpg;
      if (jpg.length <= chatPicMax) fallback ??= jpg;
    }
    return fallback;
  } catch (_) {
    return null;
  } finally {
    desc?.dispose();
  }
}

/// The picture decoded with its longer side [side] pixels (never larger than it is): its RGBA
/// bytes, width and height. The platform's decoder turns a phone's picture upright as it decodes.
Future<(Uint8List, int, int)?> _pixels(ui.ImageDescriptor desc, int w0, int h0, int side) async {
  final scale = math.min(1.0, side / math.max(w0, h0));
  final codec = await desc.instantiateCodec(
    targetWidth: w0 >= h0 ? math.max(1, (w0 * scale).round()) : null,
    targetHeight: h0 > w0 ? math.max(1, (h0 * scale).round()) : null,
  );
  try {
    final frame = await codec.getNextFrame();
    final im = frame.image;
    try {
      final data = await im.toByteData(format: ui.ImageByteFormat.rawRgba);
      return data == null ? null : (data.buffer.asUint8List(), im.width, im.height);
    } finally {
      im.dispose();
    }
  } finally {
    codec.dispose();
  }
}

Uint8List _jpeg((Uint8List, int, int, int) a) {
  final (rgba, w, h, q) = a;
  final im = img.Image.fromBytes(width: w, height: h, bytes: rgba.buffer, bytesOffset: rgba.offsetInBytes, numChannels: 4);
  return img.encodeJpg(im, quality: q);
}
