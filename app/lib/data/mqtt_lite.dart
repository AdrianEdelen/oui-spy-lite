// MQTT 3.1.1, the part the Home Assistant connector needs (home_assistant.dart): a session with
// a will (the broker says "offline" for the app when its link dies), publishing at QoS 0 or 1,
// retained or not, subscriptions and their messages, and the keep-alive. Over TCP, or TLS checked
// against the system's certificates, or against one certificate trusted by hand (its SHA-256),
// for a broker with a certificate of its own making.
//
// Nothing here logs. The user name and password go into the CONNECT packet and nowhere else: no
// error or string this file makes carries them.
import 'dart:async';
import 'dart:convert';
import 'dart:io';
import 'dart:math' as math;
import 'dart:typed_data';

import 'package:crypto/crypto.dart' as hash;
import 'steady.dart';

/// The broker said no in its CONNACK.
class MqttRefused implements Exception {
  const MqttRefused(this.code);
  final int code;

  /// The login was refused (a wrong user name or password, or a user not allowed in).
  bool get auth => code == 4 || code == 5;

  String get reason => switch (code) {
    1 => 'the broker does not speak MQTT 3.1.1',
    2 => 'the broker refused the client ID',
    3 => 'the broker is not taking connections now',
    4 => 'wrong user name or password',
    5 => 'this user is not allowed in',
    _ => 'code $code',
  };

  @override
  String toString() => 'refused: $reason';
}

/// A TLS broker whose certificate this machine does not trust (one it made itself, say): its
/// SHA-256 and whom it names, so a person can look and trust it by hand.
class MqttUntrusted implements Exception {
  const MqttUntrusted(this.sha256, this.subject);
  final String sha256, subject;
  @override
  String toString() => 'its certificate is not one this machine trusts';
}

/// The broker went quiet: no answer to the keep-alive's ping, or to the connect.
class MqttTimeout implements Exception {
  const MqttTimeout(this.what);
  final String what;
  @override
  String toString() => what;
}

/// A message from a subscription.
class MqttMessage {
  const MqttMessage(this.topic, this.payload, {this.retain = false});
  final String topic, payload;
  final bool retain;
}

/// [c]'s SHA-256 over its DER, as AB:CD:... (the form a certificate viewer shows).
String certSha256(X509Certificate c) => [for (final b in hash.sha256.convert(c.der).bytes) b.toRadixString(16).padLeft(2, '0')].join(':').toUpperCase();

/// A topic as MQTT has it: no wildcards, no empty level at either end, nothing that is not text.
bool mqttTopicOk(String t) => t.isNotEmpty && !t.contains('+') && !t.contains('#') && !t.contains('\u0000') && utf8.encode(t).length < 65536;

class MqttLite {
  MqttLite({
    required this.host,
    required this.port,
    required this.clientId,
    this.tls = false,
    this.pin = '',
    this.user = '',
    this.pass = '',
    this.keepAlive = 60,
    this.willTopic = '',
    this.willPayload = '',
  });

  final String host, clientId;
  final int port;
  final bool tls;

  /// The SHA-256 of a certificate trusted by hand ('' when none): with TLS, a broker that shows
  /// exactly this certificate is taken, whoever signed it.
  final String pin;
  final String user, pass;

  /// Seconds: the broker drops the session after half as long again with nothing heard.
  final int keepAlive;

  /// Published by the broker, retained, when the link dies without a goodbye.
  final String willTopic, willPayload;

  Socket? _s;
  final _buf = <int>[];
  Completer<int>? _connack;
  final _done = Completer<Object?>();
  final _msgs = StreamController<MqttMessage>.broadcast();
  Timer? _ping;
  DateTime _heard = timeNow();
  bool _up = false, _closing = false;
  int _id = 0;

  bool get connected => _up;

  /// Messages from the subscriptions.
  Stream<MqttMessage> get messages => _msgs.stream;

  /// Completes once the link is over: null after [close], else what ended it.
  Future<Object?> get done => _done.future;

  /// Opens the link and the session; throws [MqttRefused], [MqttUntrusted], [MqttTimeout] or
  /// the socket's own error. Once only.
  Future<void> connect({Duration timeout = const Duration(seconds: 10)}) async {
    X509Certificate? shown;
    final Socket s;
    try {
      s = tls
          ? await SecureSocket.connect(
              host,
              port,
              timeout: timeout,
              onBadCertificate: (c) {
                shown = c;
                return pin.isNotEmpty && certSha256(c) == pin.toUpperCase();
              },
            )
          : await Socket.connect(host, port, timeout: timeout);
    } on HandshakeException {
      final c = shown;
      if (c != null) throw MqttUntrusted(certSha256(c), c.subject);
      rethrow;
    }
    _s = s;
    try {
      s.setOption(SocketOption.tcpNoDelay, true);
    } catch (_) {}
    // a write that fails says so here, not as an error nobody catches
    unawaited(s.done.then<void>((_) {}, onError: (Object e) => _end(e)));
    s.listen(_data, onError: (Object e) => _end(e), onDone: () => _end(const SocketException('the broker closed the connection')), cancelOnError: true);
    final ack = _connack = Completer<int>();
    _send(0x10, _connectBody());
    final int rc;
    try {
      rc = await ack.future.timeout(timeout, onTimeout: () => throw const MqttTimeout('the broker did not answer the connect'));
    } catch (e) {
      _end(e);
      rethrow;
    }
    if (rc != 0) {
      final e = MqttRefused(rc);
      _end(e);
      throw e;
    }
    _up = true;
    _heard = timeNow();
    final every = Duration(seconds: math.max(1, keepAlive ~/ 2));
    _ping = Timer.periodic(every, (_) {
      if (!_up) return;
      // nothing from the broker for longer than the keep-alive: it is gone, whatever TCP says
      if (timeNow().difference(_heard) > Duration(seconds: keepAlive + every.inSeconds)) {
        _end(const MqttTimeout('the broker stopped answering'));
        return;
      }
      _send(0xC0, const []);
    });
  }

  /// Publishes [payload] on [topic]; false when the link is not up (nothing is kept to send later).
  bool publish(String topic, String payload, {bool retain = false, int qos = 0}) {
    if (!_up || !mqttTopicOk(topic)) return false;
    final body = <int>[..._str(topic)];
    if (qos > 0) body.addAll(_u16(_nextId()));
    body.addAll(utf8.encode(payload));
    _send(0x30 | (qos.clamp(0, 1) << 1) | (retain ? 1 : 0), body);
    return true;
  }

  /// Subscribes to [filter] (wildcards allowed) at QoS 0.
  bool subscribe(String filter) {
    if (!_up || filter.isEmpty) return false;
    _send(0x82, [..._u16(_nextId()), ..._str(filter), 0]);
    return true;
  }

  /// Says goodbye (so the broker does not publish the will) and closes the link.
  Future<void> close() async {
    if (_closing) return;
    _closing = true;
    final s = _s;
    if (s != null && _up) {
      _send(0xE0, const []);
      try {
        await s.flush().timeout(const Duration(seconds: 2));
      } catch (_) {}
    }
    _end(null);
  }

  // ------------------------------------------------------------------ the wire

  List<int> _connectBody() {
    final will = willTopic.isNotEmpty;
    var flags = 0x02; // a clean session: nothing kept for the app between links
    if (will) flags |= 0x04 | (1 << 3) | 0x20; // the will, at QoS 1, retained
    if (user.isNotEmpty) flags |= 0x80;
    if (user.isNotEmpty && pass.isNotEmpty) flags |= 0x40;
    return [
      ..._str('MQTT'),
      4, // 3.1.1
      flags,
      ..._u16(keepAlive.clamp(0, 65535)),
      ..._str(clientId),
      if (will) ...[..._str(willTopic), ..._bin(utf8.encode(willPayload))],
      if (user.isNotEmpty) ..._str(user),
      if (user.isNotEmpty && pass.isNotEmpty) ..._bin(utf8.encode(pass)),
    ];
  }

  void _send(int head, List<int> body) {
    final s = _s;
    if (s == null) return;
    final p = <int>[head, ..._len(body.length), ...body];
    try {
      s.add(Uint8List.fromList(p));
    } catch (e) {
      _end(e);
    }
  }

  void _data(Uint8List d) {
    _heard = timeNow();
    _buf.addAll(d);
    while (_buf.length >= 2) {
      var len = 0, mult = 1, i = 1;
      int b;
      do {
        if (i >= _buf.length) return; // the length is not all here yet
        b = _buf[i++];
        len += (b & 0x7F) * mult;
        mult *= 128;
        if (i > 5) return _end(const FormatException('a packet from the broker with a bad length'));
      } while (b & 0x80 != 0);
      if (_buf.length < i + len) return;
      final type = _buf[0] >> 4, flags = _buf[0] & 0x0F;
      final body = Uint8List.fromList(_buf.sublist(i, i + len));
      _buf.removeRange(0, i + len);
      _packet(type, flags, body);
    }
  }

  void _packet(int type, int flags, Uint8List b) {
    switch (type) {
      case 2: // CONNACK
        final c = _connack;
        _connack = null;
        final rc = b.length >= 2 ? b[1] : 255;
        if (c != null && !c.isCompleted) c.complete(rc);
        // a refusal ends the link now, before the broker's close says it less clearly
        if (rc != 0) _end(MqttRefused(rc));
      case 3: // PUBLISH (a subscription's)
        if (b.length < 2) return;
        final tl = (b[0] << 8) | b[1];
        if (b.length < 2 + tl) return;
        final topic = utf8.decode(b.sublist(2, 2 + tl), allowMalformed: true);
        final qos = (flags >> 1) & 3;
        var at = 2 + tl;
        if (qos > 0) {
          if (b.length < at + 2) return;
          final id = (b[at] << 8) | b[at + 1];
          at += 2;
          _send(0x40, _u16(id)); // PUBACK
        }
        if (!_msgs.isClosed) _msgs.add(MqttMessage(topic, utf8.decode(b.sublist(at), allowMalformed: true), retain: flags & 1 == 1));
      default: // PUBACK, SUBACK, PINGRESP: heard, nothing more to do
        break;
    }
  }

  void _end(Object? why) {
    if (_closing) why = null; // our own goodbye: the broker closing after it is no failure
    _up = false;
    _ping?.cancel();
    _ping = null;
    final c = _connack;
    _connack = null;
    if (c != null && !c.isCompleted) c.completeError(why ?? const SocketException('closed'));
    // what ended it first: destroying the socket runs its close handler at once, which would
    // otherwise say "closed" over the real reason
    if (!_done.isCompleted) _done.complete(why);
    final s = _s;
    _s = null;
    s?.destroy();
    if (!_msgs.isClosed) unawaited(_msgs.close());
  }

  int _nextId() => _id = _id % 65535 + 1;

  static List<int> _u16(int v) => [(v >> 8) & 0xFF, v & 0xFF];
  static List<int> _bin(List<int> b) => [..._u16(b.length), ...b];
  static List<int> _str(String s) => _bin(utf8.encode(s));

  static List<int> _len(int n) {
    final out = <int>[];
    do {
      var d = n % 128;
      n ~/= 128;
      if (n > 0) d |= 0x80;
      out.add(d);
    } while (n > 0);
    return out;
  }
}
