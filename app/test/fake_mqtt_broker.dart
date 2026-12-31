// A small MQTT 3.1.1 broker for the tests (home_assistant_test.dart, mqtt_lite_test.dart): it takes
// connections on the loopback, answers CONNECT with the return code a test sets, keeps every
// message published (and the retained ones, as a broker keeps them: an empty one clears its
// topic), answers SUBSCRIBE and PINGREQ, publishes a client's will when its link dies without a
// goodbye, and can send a subscribed client a message (Home Assistant's birth).
import 'dart:async';
import 'dart:convert';
import 'dart:io';
import 'dart:typed_data';

class FakeConnect {
  FakeConnect({required this.clientId, required this.user, required this.pass, required this.willTopic, required this.willPayload, required this.willRetain, required this.willQos, required this.keepAlive, required this.clean, required this.level});
  final String clientId, user, pass, willTopic, willPayload;
  final bool willRetain, clean;
  final int willQos, keepAlive, level;
}

class FakePublish {
  FakePublish(this.topic, this.payload, {required this.retain, required this.qos, this.will = false});
  final String topic, payload;
  final bool retain, will;
  final int qos;
  Map<String, dynamic> get json => jsonDecode(payload) as Map<String, dynamic>;
  @override
  String toString() => '$topic${retain ? ' (retained)' : ''}: $payload';
}

class FakeBroker {
  FakeBroker._(this._server) {
    _server.listen((s) => _clients.add(_Client(this, s)));
  }

  static Future<FakeBroker> start() async => FakeBroker._(await ServerSocket.bind(InternetAddress.loopbackIPv4, 0));

  final ServerSocket _server;
  int get port => _server.port;

  /// The CONNACK's return code: 0 accepted, 4 bad user name or password, 5 not authorised.
  int code = 0;

  /// Answer pings (false: a broker gone quiet).
  bool answerPings = true;

  /// Answer connects at all (false: a broker that takes the TCP link and says nothing).
  bool answerConnects = true;

  final connects = <FakeConnect>[];
  final published = <FakePublish>[];
  final retained = <String, String>{};
  final subscriptions = <String>[];
  final _clients = <_Client>[];
  int pings = 0, disconnects = 0;

  /// What was published on [topic], oldest first.
  List<FakePublish> on(String topic) => [for (final p in published) if (p.topic == topic) p];

  /// Sends every client subscribed to [topic] a message.
  void send(String topic, String payload, {int qos = 0}) {
    for (final c in _clients) {
      if (c.subs.contains(topic)) c.publish(topic, payload, qos: qos);
    }
  }

  /// Every client dropped without a word (a broker gone away): their wills go.
  void dropAll() {
    for (final c in [..._clients]) {
      c.drop();
    }
  }

  int get clients => _clients.length;

  /// Waits until [test] holds, [timeout] at most; fails the test if it never does.
  Future<void> until(bool Function() test, {Duration timeout = const Duration(seconds: 5), String? what}) async {
    final end = DateTime.now().add(timeout);
    while (!test()) {
      if (DateTime.now().isAfter(end)) throw TimeoutException('waited for ${what ?? 'the broker'}');
      await Future<void>.delayed(const Duration(milliseconds: 10));
    }
  }

  Future<void> stop() async {
    for (final c in [..._clients]) {
      c.drop(will: false);
    }
    await _server.close();
  }

  void _publish(FakePublish p) {
    published.add(p);
    if (p.retain) {
      if (p.payload.isEmpty) {
        retained.remove(p.topic);
      } else {
        retained[p.topic] = p.payload;
      }
    }
  }
}

class _Client {
  _Client(this.b, this.s) {
    s.listen(_data, onDone: () => drop(), onError: (_) => drop(), cancelOnError: true);
  }
  final FakeBroker b;
  final Socket s;
  final _buf = <int>[];
  final subs = <String>{};
  FakeConnect? hello;
  bool _gone = false, _bye = false;
  int _id = 0;

  void drop({bool will = true}) {
    if (_gone) return;
    _gone = true;
    b._clients.remove(this);
    final h = hello;
    if (will && !_bye && h != null && h.willTopic.isNotEmpty) b._publish(FakePublish(h.willTopic, h.willPayload, retain: h.willRetain, qos: h.willQos, will: true));
    s.destroy();
  }

  void publish(String topic, String payload, {int qos = 0}) {
    final t = utf8.encode(topic), p = utf8.encode(payload);
    _send(0x30 | (qos << 1), [t.length >> 8, t.length & 0xFF, ...t, if (qos > 0) ...[0, ++_id], ...p]);
  }

  void _send(int head, List<int> body) {
    if (_gone) return;
    final len = <int>[];
    var n = body.length;
    do {
      var d = n % 128;
      n ~/= 128;
      if (n > 0) d |= 0x80;
      len.add(d);
    } while (n > 0);
    s.add(Uint8List.fromList([head, ...len, ...body]));
  }

  void _data(Uint8List d) {
    _buf.addAll(d);
    while (_buf.length >= 2) {
      var len = 0, mult = 1, i = 1;
      int c;
      do {
        if (i >= _buf.length) return;
        c = _buf[i++];
        len += (c & 0x7F) * mult;
        mult *= 128;
      } while (c & 0x80 != 0);
      if (_buf.length < i + len) return;
      final type = _buf[0] >> 4, flags = _buf[0] & 0x0F;
      final body = _buf.sublist(i, i + len);
      _buf.removeRange(0, i + len);
      _packet(type, flags, body);
    }
  }

  void _packet(int type, int flags, List<int> p) {
    var at = 0;
    int u16() => (p[at++] << 8) | p[at++];
    List<int> bin() {
      final n = u16();
      final out = p.sublist(at, at + n);
      at += n;
      return out;
    }

    String str() => utf8.decode(bin());
    switch (type) {
      case 1: // CONNECT
        str(); // MQTT
        final level = p[at++], f = p[at++], keep = u16();
        final id = str();
        final hasWill = f & 0x04 != 0;
        final wt = hasWill ? str() : '';
        final wp = hasWill ? utf8.decode(bin()) : '';
        final user = f & 0x80 != 0 ? str() : '';
        final pass = f & 0x40 != 0 ? utf8.decode(bin()) : '';
        hello = FakeConnect(clientId: id, user: user, pass: pass, willTopic: wt, willPayload: wp, willRetain: f & 0x20 != 0, willQos: (f >> 3) & 3, keepAlive: keep, clean: f & 0x02 != 0, level: level);
        b.connects.add(hello!);
        if (!b.answerConnects) return;
        _send(0x20, [0, b.code]);
        if (b.code != 0) drop(will: false);
      case 3: // PUBLISH
        final topic = str();
        final qos = (flags >> 1) & 3;
        int? id;
        if (qos > 0) id = u16();
        b._publish(FakePublish(topic, utf8.decode(p.sublist(at)), retain: flags & 1 == 1, qos: qos));
        if (id != null) _send(0x40, [id >> 8, id & 0xFF]);
      case 8: // SUBSCRIBE
        final id = u16();
        final granted = <int>[];
        while (at < p.length) {
          final f = str();
          at++; // its QoS
          subs.add(f);
          b.subscriptions.add(f);
          granted.add(0);
        }
        _send(0x90, [id >> 8, id & 0xFF, ...granted]);
        for (final f in subs) {
          final r = b.retained[f];
          if (r != null) publish(f, r);
        }
      case 12: // PINGREQ
        b.pings++;
        if (b.answerPings) _send(0xD0, const []);
      case 14: // DISCONNECT
        _bye = true;
        b.disconnects++;
        drop(will: false);
    }
  }
}
