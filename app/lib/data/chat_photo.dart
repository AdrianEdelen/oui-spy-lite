// A conversation's photo (Talk > Chat): any picture on the phone or the computer, cropped to the
// circle a conversation's picture is drawn in and kept as a small square JPEG ([chatPhotoSide]
// pixels, [chatPhotoMax] bytes at most: a few seconds on the mesh). Only its pixels go: nothing
// of the file it came from (the place a phone wrote into it, the camera, the time).
//
// A direct message's photo is this device's alone, as the name and icon given it here are. A
// group's goes to its members as a picture in the group (sealed under its key, as its pictures
// are), marked in the JPEG itself as the group's photo: a comment segment right after its start
// ([chatPhotoMark]), which every decoder passes over, naming the group and the version of its info
// the photo goes with. The info says the group shows its photo: [chatPhotoIcon] for its icon. An
// app from before photos shows the picture as a picture, and one of its icons for the group.
import 'dart:convert';
import 'dart:math' as math;
import 'dart:ui' as ui;

import 'package:flutter/foundation.dart';
import 'package:image/image.dart' as img;

/// A group's info's icon when the group shows its photo (the boards carry the icon as it is:
/// chat_core.h chat_info_t).
const chatPhotoIcon = 255;

/// A photo's side, in pixels: sharp where it is drawn (the list's 52, the info page's 76).
const chatPhotoSide = 128;

/// A photo's most, in bytes: under 50 of the mesh's 176-byte pieces (talk_pic.dart), a few seconds.
const chatPhotoMax = 8192;

/// The size a photo is made when it can be.
const chatPhotoTarget = 6144;

/// The sides and JPEG qualities tried, the best first, until one is [chatPhotoTarget] bytes or fewer.
const chatPhotoSteps = [(128, 80), (128, 70), (128, 60), (128, 50), (112, 50), (96, 50), (96, 35)];

/// The longest side a picture is opened at to be cropped: zoomed in its most ([chatPhotoZoomMax]),
/// what is cropped is still [chatPhotoSide] pixels of it.
const chatPhotoOpenSide = 1280;

/// The most a picture can be zoomed in, cropping.
const chatPhotoZoomMax = 8.0;

const _markTag = 'OUISPY-PHOTO';
final _markRe = RegExp(r'^OUISPY-PHOTO (g[0-9A-F]{6}) (\d{1,5})$');

/// [jpg] marked as group [conv]'s photo, for its info's version [ver]: a JPEG comment (FF FE)
/// right after the JPEG's start. A mark it had is taken out first.
Uint8List chatPhotoMark(Uint8List jpg, String conv, int ver) {
  final bare = chatPhotoUnmark(jpg);
  final text = ascii.encode('$_markTag $conv $ver');
  final len = text.length + 2;
  return Uint8List.fromList([0xFF, 0xD8, 0xFF, 0xFE, len >> 8, len & 0xFF, ...text, ...bare.sublist(2)]);
}

/// The mark in [jpg]: the group it is the photo of and its info's version; null when it has none
/// (any other picture), or is not a JPEG.
({String conv, int ver})? chatPhotoMarkOf(Uint8List jpg) {
  final at = _markAt(jpg);
  if (at == null) return null;
  final m = _markRe.firstMatch(String.fromCharCodes(jpg, at.$1, at.$2));
  return m == null ? null : (conv: m[1]!, ver: int.parse(m[2]!));
}

/// [jpg] without its mark: as it was made.
Uint8List chatPhotoUnmark(Uint8List jpg) {
  final at = _markAt(jpg);
  if (at == null) return jpg;
  return Uint8List.fromList([...jpg.sublist(0, 2), ...jpg.sublist(at.$2)]);
}

/// Where the mark's text is in [b] (its start and end) when the JPEG's first segment is the mark.
(int, int)? _markAt(Uint8List b) {
  if (b.length < 8 || b[0] != 0xFF || b[1] != 0xD8 || b[2] != 0xFF || b[3] != 0xFE) return null;
  final len = b[4] << 8 | b[5]; // the segment's length counts its own two bytes
  final end = 4 + len;
  if (len < 2 + _markTag.length || end > b.length) return null;
  if (String.fromCharCodes(b, 6, 6 + _markTag.length) != _markTag) return null;
  return (6, end);
}

/// A picture opened to be cropped: drawn as [image], cropped from [rgba] (its pixels, [width] by
/// [height]).
class ChatPhotoSource {
  ChatPhotoSource(this.image, this.rgba);
  final ui.Image image;
  final Uint8List rgba;
  int get width => image.width;
  int get height => image.height;
  void dispose() => image.dispose();
}

/// [src] (any picture the platform reads: JPEG, PNG, HEIC on a phone, ...) opened upright, its
/// longer side [chatPhotoOpenSide] pixels at most; null when it cannot be read.
Future<ChatPhotoSource?> chatPhotoOpen(Uint8List src) async {
  ui.ImageDescriptor? desc;
  ui.Codec? codec;
  try {
    desc = await ui.ImageDescriptor.encoded(await ui.ImmutableBuffer.fromUint8List(src));
    final w0 = desc.width, h0 = desc.height;
    if (w0 <= 0 || h0 <= 0) return null;
    final scale = math.min(1.0, chatPhotoOpenSide / math.max(w0, h0));
    codec = await desc.instantiateCodec(
      targetWidth: w0 >= h0 ? math.max(1, (w0 * scale).round()) : null,
      targetHeight: h0 > w0 ? math.max(1, (h0 * scale).round()) : null,
    );
    final im = (await codec.getNextFrame()).image;
    final data = await im.toByteData(format: ui.ImageByteFormat.rawRgba);
    if (data == null) {
      im.dispose();
      return null;
    }
    return ChatPhotoSource(im, data.buffer.asUint8List(data.offsetInBytes, data.lengthInBytes));
  } catch (_) {
    return null;
  } finally {
    codec?.dispose();
    desc?.dispose();
  }
}

/// The square of a picture's pixels ([rgba], [width] by [height]) at ([x], [y]), [side] pixels a
/// side, as a photo: [chatPhotoSide] pixels a side (fewer only when that cannot fit), a JPEG of
/// [chatPhotoTarget] bytes or fewer, else of [chatPhotoMax]; null when none fits.
Future<Uint8List?> chatPhotoCrop(Uint8List rgba, int width, int height, int x, int y, int side) =>
    compute(_crop, (rgba, width, height, x, y, side));

Uint8List? _crop((Uint8List, int, int, int, int, int) a) {
  final (rgba, w, h, x0, y0, s0) = a;
  if (w <= 0 || h <= 0 || rgba.length < w * h * 4) return null;
  final side = math.min(math.max(s0, 1), math.min(w, h));
  final x = math.min(math.max(x0, 0), w - side), y = math.min(math.max(y0, 0), h - side);
  final im = img.Image.fromBytes(width: w, height: h, bytes: rgba.buffer, bytesOffset: rgba.offsetInBytes, numChannels: 4);
  final square = img.copyCrop(im, x: x, y: y, width: side, height: side);
  Uint8List? fallback;
  img.Image? small;
  var last = 0;
  for (final (px, q) in chatPhotoSteps) {
    if (px != last) {
      last = px;
      small = img.copyResize(square, width: px, height: px, interpolation: px < side ? img.Interpolation.average : img.Interpolation.cubic);
    }
    final jpg = img.encodeJpg(small!, quality: q);
    if (jpg.length <= chatPhotoTarget) return jpg;
    if (jpg.length <= chatPhotoMax) fallback ??= jpg;
  }
  return fallback;
}
