// Keeping nodes with you (data/node_ops.dart). Carrying them with this phone ([Carry]): any number
// at once, each taken and let go on its own, every fix going to each one carried (the user: "in
// fleet list we can take multiples somehow"). Riding with the board on the link (`ride`, RIDE
// lines): its list read, its commands, and which way a node's page offers ([keepWay]).
import 'package:flutter_test/flutter_test.dart';
import 'package:geolocator/geolocator.dart';
import 'package:ouispy_mesh/data/node_ops.dart';
import 'package:ouispy_mesh/data/recon_ctl.dart';

Position _at(double lat) => Position(
  latitude: lat,
  longitude: -75,
  timestamp: DateTime.now(),
  accuracy: 5,
  altitude: 0,
  altitudeAccuracy: 0,
  heading: 0,
  headingAccuracy: 0,
  speed: 0,
  speedAccuracy: 0,
);

void main() {
  final placed = <(String, double)>[];
  final c = Carry.I;

  setUp(() {
    placed.clear();
    c.testPlace = (id, p) async => placed.add((id, p.latitude));
  });

  tearDown(() async {
    await c.stop();
    c.testPlace = null;
  });

  test('several nodes at once: each fix goes to every one carried', () async {
    await c.start('AAAA01');
    await c.start('BBBB02');
    expect(c.nodes, ['AAAA01', 'BBBB02']);
    expect(c.carrying('AAAA01') && c.carrying('BBBB02'), isTrue);
    await c.fixForTest(_at(35));
    expect(placed, [('AAAA01', 35.0), ('BBBB02', 35.0)]);
  });

  test('taking one more keeps the others carried, and places it from the last fix at once', () async {
    await c.start('AAAA01');
    await c.fixForTest(_at(35));
    placed.clear();
    await c.start('BBBB02');
    expect(c.carrying('AAAA01'), isTrue, reason: 'taking another never lets the first go');
    expect(placed, [('BBBB02', 35.0)]);
  });

  test('each node gets a fix every 2 s, or sooner once the phone moved 3 m', () async {
    await c.start('AAAA01');
    await c.fixForTest(_at(35));
    await c.fixForTest(_at(35.000001)); // 0.1 m on, at once: not sent again
    expect(placed, hasLength(1));
    await c.fixForTest(_at(35.0001)); // 11 m on: sent
    expect(placed, [('AAAA01', 35.0), ('AAAA01', 35.0001)]);
  });

  test('letting one go keeps the rest; stop() with no node lets every one go', () async {
    await c.start('AAAA01');
    await c.start('BBBB02');
    await c.stop('AAAA01');
    expect(c.nodes, ['BBBB02']);
    await c.fixForTest(_at(35));
    expect(placed, [('BBBB02', 35.0)]);
    await c.stop();
    expect(c.nodes, isEmpty);
    placed.clear();
    await c.fixForTest(_at(36));
    expect(placed, isEmpty, reason: 'nothing carried, nothing placed');
  });

  test('the same node taken twice is carried once', () async {
    await c.start('AAAA01');
    await c.start('AAAA01');
    expect(c.nodes, ['AAAA01']);
  });

  test('RIDE: the riders the board says, how many it takes, whether they are kept', () {
    final r = ReconCtl();
    expect(r.rideKnown, isFalse, reason: 'older firmware says nothing: the phone carries instead');
    r.parse('RIDE {"by":"49709C","n":2,"max":8,"kept":true,"riders":["ad5484","112233"]}', 1);
    expect(r.rideKnown, isTrue);
    expect(r.riders, ['AD5484', '112233']);
    expect(r.rideMax, 8);
    expect(r.rideKept, isTrue);
    r.parse('RIDE {"by":"49709C","n":0,"max":8,"kept":false,"riders":[]}', 2);
    expect(r.riders, isEmpty);
    expect(r.rideKept, isFalse);
    expect(ReconCmd.rideAdd('ad5484'), 'ride add AD5484');
    expect(ReconCmd.rideDel('AD5484'), 'ride del AD5484');
  });

  group('keepWay: how a node page keeps a node with you', () {
    KeepWay way(
      String id, {
      String board = '49709C',
      bool phoneGps = true,
      bool carried = false,
      bool rideKnown = true,
      List<String> riders = const [],
      int rideMax = 8,
    }) => keepWay(id, board: board, phoneGps: phoneGps, carried: carried, rideKnown: rideKnown, riders: riders, rideMax: rideMax);

    test("the board on the link: the phone's GPS, or its own", () {
      expect(way('49709C'), KeepWay.gps);
      expect(way('49709c', phoneGps: false), KeepWay.ownGps);
    });

    test('another node rides with it, can, or cannot once its list is full', () {
      expect(way('AD5484', riders: ['AD5484']), KeepWay.riding);
      expect(way('ad5484', riders: ['AD5484']), KeepWay.riding);
      expect(way('AD5484'), KeepWay.ride);
      expect(way('AD5484', riders: [for (var i = 0; i < 8; i++) 'AA000$i']), KeepWay.rideFull);
    });

    test('the phone carries it with no board that takes riders, and while it carries it', () {
      expect(way('AD5484', board: ''), KeepWay.carry);
      expect(way('AD5484', rideKnown: false), KeepWay.carry);
      expect(way('AD5484', carried: true, riders: ['AD5484']), KeepWay.carry, reason: 'its Stop stays in reach');
    });
  });
}
