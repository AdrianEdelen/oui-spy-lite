// Away from the Recon for a while, then back (the user, 2026-11-25: "my recon will reconnect,
// but i still get the popups at the bottom, something like node disconnected"). The phone's
// link going down is not the nodes dropping off, and nothing is asked of the board over a dead
// link (each ask said "the node is not connected" at the bottom, two every 2 minutes), so no
// popup piles up meanwhile; back, a node gets its whole timeout to be heard again. With the
// link up all along, a node that stops being heard still drops off, said once. And a toast
// raised with the app out of sight is not kept to play on return; a new one takes the place
// of any still up or waiting.
import 'dart:async';

import 'package:flutter/material.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/local_mesh.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/store.dart';
import 'package:ouispy_mesh/data/usb_link.dart';
import 'package:ouispy_mesh/theme.dart';
import 'package:shared_preferences/shared_preferences.dart';

class _Link implements LineLink {
  final _l = StreamController<String>.broadcast();
  final _s = StreamController<bool>.broadcast();
  bool up = true;
  final sent = <String>[];
  @override
  String get name => 'OUI-SPY Recon 49709C';
  @override
  bool get open => up;
  @override
  Stream<String> get lines => _l.stream;
  @override
  Stream<bool> get state => _s.stream;
  @override
  Future<bool> start() async => true;
  @override
  Future<void> stop() async {}
  @override
  Future<void> send(String line) async => sent.add(line);
  void feed(String l) => _l.add(l);

  /// The link goes ([v] false: the phone carried out of reach) or comes back.
  void set(bool v) {
    up = v;
    _s.add(v);
  }
}

const _self = '49709C';

/// The Recon's telemetry: itself the home, and [ids] its mesh roster.
String _roster(List<String> ids) =>
    'TLM {"v":1,"id":"$_self","role":"home","mode":"scan","mesh":1,"ch":4,"n":${ids.length},"kind":"reconblue","nodes":['
    '${[for (final id in ids) '{"id":"$id","role":"remote","last":1,"pkts":5,"rssi":-70}'].join(',')}]}';

Future<void> _settle([int ms = 20]) => Future.delayed(Duration(milliseconds: ms));

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();
  SharedPreferences.setMockInitialValues({});

  group('the phone and its Recon', () {
    late double t;
    late Model m;
    late _Link link;
    late LocalMesh mesh;
    late List<String> toasts;
    late StreamSubscription<String> sub;
    final downSay = Model.nodeDownSayS;

    setUp(() async {
      t = 1800000000.0;
      localMeshNow = () => t;
      Model.nodeDownSayS = 0.02; // the model's wait before it says a node dropped off
      m = Model();
      link = _Link();
      mesh = LocalMesh(m, link, store: MeshStore.test(null, false));
      toasts = [];
      sub = m.toasts.listen(toasts.add);
      await mesh.start();
    });
    tearDown(() async {
      await sub.cancel();
      await mesh.stop();
      localMeshNow = null;
      Model.nodeDownSayS = downSay;
    });

    /// [s] seconds on the clock, a tick every 5; with [roster] the Recon reports it each time.
    Future<void> run(int s, {List<String>? roster}) async {
      for (var i = 0; i < s; i += 5) {
        t += 5;
        if (roster != null) {
          link.feed(_roster(roster));
          await _settle(1);
        }
        mesh.tickForTest();
      }
      await _settle(600); // the model's own wait, and its toast's
    }

    test('an hour away and back: no node said to drop off, nothing asked of the dead link', () async {
      link.feed(_roster(['AD5484', '712CD0']));
      await _settle();
      for (final id in [_self, 'AD5484', '712CD0']) {
        expect(m.nodes[id]?.online, isTrue, reason: id);
      }
      // the phone goes, the Recon stays out of reach for an hour
      link.set(false);
      await _settle();
      await run(3600);
      expect(toasts, isEmpty, reason: 'nothing said while away: $toasts');
      expect(link.sent.where((l) => l.contains('status')), isEmpty);
      for (final id in [_self, 'AD5484', '712CD0']) {
        expect(m.nodes[id]?.flagOnline, isTrue, reason: '$id: not aged off while the phone could not hear it');
        expect(m.nodes[id]?.online, isFalse, reason: '$id: shown as not reachable');
      }
      // back: the Recon links again and reports one of its two
      link.set(true);
      await run(60, roster: ['AD5484']);
      expect(toasts, isEmpty, reason: 'back: no popups for the hour away: $toasts');
      expect(m.nodes['AD5484']?.online, isTrue);
      expect(m.nodes[_self]?.online, isTrue);
    });

    test('the link up all along: a node that stops being heard drops off, said once', () async {
      link.feed(_roster(['AD5484', '712CD0']));
      await _settle();
      await run(30, roster: ['AD5484', '712CD0']);
      expect(toasts, isEmpty);
      await run(150, roster: ['AD5484']);
      expect(toasts.where((s) => s.contains('dropped off')).toList(), ['712CD0 dropped off the mesh']);
      expect(toasts.where((s) => s.contains('not connected')), isEmpty);
    });
  });

  testWidgets('a toast with the app out of sight is not kept; a new one takes the place of the last', (t) async {
    late BuildContext ctx;
    await t.pumpWidget(
      MaterialApp(
        home: Scaffold(
          body: Builder(
            builder: (c) {
              ctx = c;
              return const SizedBox.expand();
            },
          ),
        ),
      ),
    );
    void life(List<AppLifecycleState> to) {
      for (final s in to) {
        t.binding.handleAppLifecycleStateChanged(s);
      }
    }

    life([AppLifecycleState.inactive, AppLifecycleState.hidden, AppLifecycleState.paused]);
    showToast(ctx, const SnackBar(content: Text('the node is not connected')));
    showToast(ctx, const SnackBar(content: Text('AD5484 dropped off the mesh')));
    await t.pump();
    life([AppLifecycleState.hidden, AppLifecycleState.inactive, AppLifecycleState.resumed]);
    await t.pumpAndSettle();
    expect(find.text('the node is not connected'), findsNothing);
    expect(find.text('AD5484 dropped off the mesh'), findsNothing);
    // on screen: a burst ends on its last word
    showToast(ctx, const SnackBar(content: Text('one')));
    showToast(ctx, const SnackBar(content: Text('two')));
    showToast(ctx, const SnackBar(content: Text('three')));
    await t.pumpAndSettle();
    expect(find.text('three'), findsOneWidget);
    expect(find.text('one'), findsNothing);
    expect(find.text('two'), findsNothing);
    // and nothing waiting plays after it
    for (var i = 0; i < 12; i++) {
      await t.pump(const Duration(seconds: 1));
      expect(find.text('one'), findsNothing);
      expect(find.text('two'), findsNothing);
    }
    await t.pumpAndSettle();
    expect(find.byType(SnackBar), findsNothing);
  });
}
