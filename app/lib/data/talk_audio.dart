// TALK's speaker and microphone on this phone or this Mac. The app carries no audio package
// (desk_audio.dart): both are done natively, mono 16-bit at talkAudioRate (16 kHz), through the
// channel ouispy/talk (Android: TalkAudio.kt; the Mac: MainFlutterWindow.swift's TalkAudio; an
// iPhone: AppDelegate.swift's TalkAudio, the Mac's with an audio session around it):
//   playStart {rate}         the speaker on (Android: an AudioTrack kept fed with silence between
//                            frames, so a frame plays the moment it comes; the Mac and an iPhone:
//                            an AVAudioEngine player node, its mixer resampling)
//   play {pcm}               samples to play after the ones before, int16 little-endian; answers
//                            how many ms are still queued
//   playStop                 the speaker off, what was queued dropped
//   micStart {rate}          the microphone on; while on, ouispy/talk/mic sends its samples in
//                            chunks of about 20 ms (Android: AudioRecord, voice communication;
//                            the Mac and an iPhone: an input tap converted to mono at the rate)
//   micStop                  the microphone off
//   micPermission {ask}      the Mac's and an iPhone's microphone permission (asked once when
//                            [ask]); Android's goes through ouispy/perm (mic, micGranted), as
//                            Bluetooth's does
// Linux has no channel: the system's own tools play and record through a pipe
// (talk_audio_linux.dart). Other platforms have none of it: [TalkAudio.supported] is false, and
// every call does nothing.
import 'dart:async';
import 'dart:io' show Platform;
import 'dart:typed_data';

import 'package:flutter/foundation.dart';
import 'package:flutter/services.dart';

import 'talk_audio_linux.dart';
import 'talk_codec.dart' show talkAudioRate;

class TalkAudio {
  TalkAudio();
  static final I = TalkAudio();

  static const _ch = MethodChannel('ouispy/talk');
  static const _micCh = EventChannel('ouispy/talk/mic');
  static const _perm = MethodChannel('ouispy/perm');

  /// Voice plays and the microphone talks here: Android, an iPhone, the Mac and Linux.
  bool get supported => !kIsWeb && (Platform.isAndroid || Platform.isIOS || Platform.isMacOS || Platform.isLinux);

  /// Linux's, through the system's own player and recorder.
  late final _lx = LinuxTalkAudio();

  StreamSubscription<dynamic>? _micSub;
  void Function(Int16List pcm)? _onMic;

  /// The speaker on; false when it could not be.
  Future<bool> playStart() async {
    if (!supported) return false;
    if (Platform.isLinux) return _lx.playStart();
    try {
      return await _ch.invokeMethod<bool>('playStart', {'rate': talkAudioRate}) ?? false;
    } catch (e) {
      debugPrint('talk: no speaker: $e');
      return false;
    }
  }

  /// [pcm] to play after what is queued; the ms still queued, as the speaker counts them.
  Future<int> play(Int16List pcm) async {
    if (!supported || pcm.isEmpty) return 0;
    if (Platform.isLinux) return _lx.play(pcm);
    try {
      return await _ch.invokeMethod<int>('play', {'pcm': _bytes(pcm)}) ?? 0;
    } catch (_) {
      return 0;
    }
  }

  Future<void> playStop() async {
    if (!supported) return;
    if (Platform.isLinux) return _lx.playStop();
    try {
      await _ch.invokeMethod<void>('playStop');
    } catch (_) {}
  }

  /// Whether the app may use the microphone; asked for once when [ask] and not yet answered.
  Future<bool> micPermission({bool ask = true}) async {
    if (!supported) return false;
    if (Platform.isLinux) return _lx.micAllowed();
    try {
      if (Platform.isAndroid) return await _perm.invokeMethod<bool>(ask ? 'mic' : 'micGranted') ?? false;
      return await _ch.invokeMethod<bool>('micPermission', {'ask': ask}) ?? false;
    } catch (_) {
      return false;
    }
  }

  /// The microphone on, its samples to [onPcm] as they come; false when it could not be (no
  /// permission, no microphone, taken by another app).
  Future<bool> micStart(void Function(Int16List pcm) onPcm) async {
    if (!supported) return false;
    if (Platform.isLinux) return _lx.micStart(onPcm);
    _onMic = onPcm;
    _micSub ??= _micCh.receiveBroadcastStream().listen((d) {
      if (d is Uint8List) _onMic?.call(_samples(d));
    }, onError: (_) {});
    try {
      return await _ch.invokeMethod<bool>('micStart', {'rate': talkAudioRate}) ?? false;
    } catch (e) {
      debugPrint('talk: no microphone: $e');
      return false;
    }
  }

  Future<void> micStop() async {
    _onMic = null;
    if (!supported) return;
    if (Platform.isLinux) return _lx.micStop();
    try {
      await _ch.invokeMethod<void>('micStop');
    } catch (_) {}
  }

  static Uint8List _bytes(Int16List pcm) {
    final b = ByteData(pcm.length * 2);
    for (var i = 0; i < pcm.length; i++) {
      b.setInt16(2 * i, pcm[i], Endian.little);
    }
    return b.buffer.asUint8List();
  }

  static Int16List _samples(Uint8List d) {
    final b = ByteData.sublistView(d);
    final out = Int16List(d.length ~/ 2);
    for (var i = 0; i < out.length; i++) {
      out[i] = b.getInt16(2 * i, Endian.little);
    }
    return out;
  }
}
