// The MQTT client the Home Assistant connector runs on (lib/data/mqtt_lite.dart), against the
// fake broker: the CONNECT (a clean session, the keep-alive, the will at QoS 1 retained, the login
// only when there is one), a refusal said in words, publishing retained or not at QoS 0 and 1,
// subscriptions, the keep-alive's pings and a broker that stops answering them, a goodbye that
// keeps the will from going, and TLS: a broker with a certificate of its own is refused with its
// SHA-256 until that is trusted, then taken.
import 'dart:async';
import 'dart:io';

import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/mqtt_lite.dart';

import 'fake_mqtt_broker.dart';

void main() {
  late FakeBroker b;
  setUp(() async => b = await FakeBroker.start());
  tearDown(() => b.stop());

  MqttLite client({String user = '', String pass = '', int keepAlive = 60, String will = 'ouispy/x/status'}) =>
      MqttLite(host: '127.0.0.1', port: b.port, clientId: 'ouispy-test', user: user, pass: pass, keepAlive: keepAlive, willTopic: will, willPayload: 'offline');

  test('CONNECT: a clean session, the keep-alive, the will retained at QoS 1, the login', () async {
    final c = client(user: 'ha', pass: 'pw');
    await c.connect();
    expect(c.connected, isTrue);
    final h = b.connects.single;
    expect(h.level, 4, reason: 'MQTT 3.1.1');
    expect(h.clientId, 'ouispy-test');
    expect(h.clean, isTrue);
    expect(h.keepAlive, 60);
    expect((h.willTopic, h.willPayload, h.willRetain, h.willQos), ('ouispy/x/status', 'offline', true, 1));
    expect((h.user, h.pass), ('ha', 'pw'));
    await c.close();
  });

  test('no login: neither the user name nor the password flag', () async {
    final c = client(pass: 'a password with no user is not sent');
    await c.connect();
    expect((b.connects.single.user, b.connects.single.pass), ('', ''));
    await c.close();
  });

  test('refused: the code in words, and whether it was the login', () async {
    b.code = 4;
    final c = client(user: 'ha', pass: 'wrong');
    await expectLater(c.connect(), throwsA(isA<MqttRefused>().having((e) => e.auth, 'auth', isTrue).having((e) => e.reason, 'reason', 'wrong user name or password')));
    expect(c.connected, isFalse);
    expect(await c.done, isA<MqttRefused>());
    b.code = 3;
    await expectLater(client().connect(), throwsA(isA<MqttRefused>().having((e) => e.auth, 'auth', isFalse)));
  });

  test('a broker that never answers the connect: a timeout, not a hang', () async {
    b.answerConnects = false;
    await expectLater(client().connect(timeout: const Duration(milliseconds: 300)), throwsA(isA<MqttTimeout>()));
  });

  test('nothing listening: the socket error', () async {
    final port = b.port;
    await b.stop();
    await expectLater(MqttLite(host: '127.0.0.1', port: port, clientId: 'x').connect(timeout: const Duration(seconds: 2)), throwsA(isA<SocketException>()));
  });

  test('publish: retained or not, QoS 0 or 1; an empty retained message clears its topic', () async {
    final c = client();
    await c.connect();
    expect(c.publish('a/b', 'one', retain: true), isTrue);
    expect(c.publish('a/c', 'two', qos: 1), isTrue);
    expect(c.publish('a/+', 'a wildcard is no topic'), isFalse);
    await b.until(() => b.published.length == 2);
    expect([for (final p in b.published) (p.topic, p.payload, p.retain, p.qos)], [('a/b', 'one', true, 0), ('a/c', 'two', false, 1)]);
    expect(b.retained, {'a/b': 'one'});
    c.publish('a/b', '', retain: true);
    await b.until(() => b.published.length == 3);
    expect(b.retained, isEmpty);
    // a long one: the remaining length takes more than one byte
    final long = 'x' * 70000;
    c.publish('a/long', long);
    await b.until(() => b.published.length == 4);
    expect(b.published.last.payload, long);
    await c.close();
  });

  test('subscribe: a message to it arrives, its topic and payload', () async {
    final c = client();
    await c.connect();
    final got = <MqttMessage>[];
    c.messages.listen(got.add);
    expect(c.subscribe('homeassistant/status'), isTrue);
    await b.until(() => b.subscriptions.contains('homeassistant/status'));
    b.send('homeassistant/status', 'online', qos: 1);
    await b.until(() => got.isNotEmpty);
    expect((got.single.topic, got.single.payload), ('homeassistant/status', 'online'));
    await c.close();
  });

  test('keep-alive: it pings; a broker that stops answering ends the link', () async {
    final c = client(keepAlive: 1);
    await c.connect();
    await b.until(() => b.pings >= 1, timeout: const Duration(seconds: 3));
    expect(c.connected, isTrue);
    b.answerPings = false;
    final why = await c.done.timeout(const Duration(seconds: 6));
    expect(why, isA<MqttTimeout>());
    expect(c.connected, isFalse);
  });

  test('close says goodbye, so the will does not go; a link that dies sends it', () async {
    final c = client();
    await c.connect();
    await c.close();
    await b.until(() => b.disconnects == 1);
    expect(b.published.where((p) => p.will), isEmpty);
    expect(await c.done, isNull);

    final d = client();
    await d.connect();
    await b.until(() => b.clients == 1);
    b.dropAll();
    expect(await d.done.timeout(const Duration(seconds: 2)), isNotNull);
    expect(b.published.where((p) => p.will).single.payload, 'offline');
    expect(b.retained['ouispy/x/status'], 'offline');
  });

  group('TLS', () {
    String? dir;
    setUpAll(() async {
      // a certificate of its own making, as a home broker's often is; made here, so no key is kept
      // in the repo (no openssl: these are skipped)
      try {
        final d = (await Directory.systemTemp.createTemp('mqtt_tls')).path;
        final r = await Process.run('openssl', ['req', '-x509', '-newkey', 'rsa:2048', '-nodes', '-keyout', '$d/key.pem', '-out', '$d/cert.pem', '-days', '2', '-subj', '/CN=broker.test']);
        if (r.exitCode == 0) dir = d;
      } catch (_) {}
    });

    Future<SecureServerSocket> serve() async {
      final ctx = SecurityContext()
        ..useCertificateChain('$dir/cert.pem')
        ..usePrivateKey('$dir/key.pem');
      final s = await SecureServerSocket.bind(InternetAddress.loopbackIPv4, 0, ctx);
      s.listen((c) {
        // a CONNACK for the CONNECT, enough to say the session is up
        c.listen((d) {
          if (d.isNotEmpty && d.first >> 4 == 1) c.add([0x20, 2, 0, 0]);
        }, onError: (_) {});
        unawaited(c.done.then((_) {}, onError: (_) {})); // the client gone first: no matter
      }, onError: (_) {}); // a handshake the client gave up on (the certificate refused)
      return s;
    }

    test('a broker with its own certificate: refused with its SHA-256, taken once trusted', () async {
      if (dir == null) return markTestSkipped('no openssl here');
      final s = await serve();
      addTearDown(s.close);
      final first = MqttLite(host: '127.0.0.1', port: s.port, clientId: 'x', tls: true);
      MqttUntrusted? u;
      try {
        await first.connect();
      } on MqttUntrusted catch (e) {
        u = e;
      }
      expect(u, isNotNull);
      expect(u!.sha256, matches(RegExp(r'^([0-9A-F]{2}:){31}[0-9A-F]{2}$')));
      expect(u.subject, contains('broker.test'));
      final pinned = MqttLite(host: '127.0.0.1', port: s.port, clientId: 'x', tls: true, pin: u.sha256);
      await pinned.connect();
      expect(pinned.connected, isTrue);
      await pinned.close();
      // another certificate's SHA-256 is no trust
      final other = MqttLite(host: '127.0.0.1', port: s.port, clientId: 'x', tls: true, pin: '00:${u.sha256.substring(3)}');
      await expectLater(other.connect(), throwsA(isA<MqttUntrusted>()));
    });
  });
}
