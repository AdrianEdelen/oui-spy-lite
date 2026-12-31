library;

import 'dart:typed_data';

const opusMaxFrame = 2880;
const opusMaxPacket = 400;

bool get opusAvailable => false;

class OpusVoiceEncoder {
  OpusVoiceEncoder({
    this.rate = 16000,
    this.bitrate = 20000,
    this.complexity = 6,
    this.loss = 15,
  });
  final int rate, bitrate, complexity, loss;

  Uint8List encode(Int16List pcm, {int cap = opusMaxPacket}) =>
      throw StateError('Opus voice codec is not included in OUI-SPY Lite');

  void dispose() {}
}

class OpusVoiceDecoder {
  OpusVoiceDecoder({this.rate = 16000});
  final int rate;

  Int16List decode(Uint8List? packet, {int frame = 640, bool fec = false}) =>
      throw StateError('Opus voice codec is not included in OUI-SPY Lite');

  void dispose() {}
}
