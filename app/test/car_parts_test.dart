// What the app's pages are made of on a car's screen (car_side.dart, theme.dart): the column of keys beside
// a list, the panel at the side in place of a sheet, the boxes that ask. And on a phone each of them is
// what it always was.
import 'package:flutter/material.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/car_screen.dart';
import 'package:ouispy_mesh/data/desk.dart';
import 'package:ouispy_mesh/data/sounds.dart';
import 'package:ouispy_mesh/theme.dart';
import 'package:ouispy_mesh/views/common.dart';

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();

  /// A page's room on an 800 x 480 radio, as the app draws it there; or a phone's.
  const radio = Size(667, 400), phone = Size(390, 844);

  Future<void> show(WidgetTester t, Widget page, {required bool car}) async {
    t.view
      ..devicePixelRatio = 1
      ..physicalSize = car ? radio : phone;
    CarScreen.I.wear(car);
    addTearDown(() {
      CarScreen.I.wear(false);
      t.view.reset();
    });
    await t.pumpWidget(MaterialApp(theme: buildTheme(), home: Scaffold(body: page)));
  }

  Widget asks(void Function(BuildContext) f) => Builder(builder: (c) => Center(child: TextButton(onPressed: () => f(c), child: const Text('ask'))));

  Future<void> ask(WidgetTester t) async {
    await t.tap(find.text('ask'));
    await t.pumpAndSettle();
  }

  group('the column', () {
    testWidgets('a page with nothing to show keeps its keys there; a phone has them over the page', (t) async {
      Widget page() => Builder(builder: (c) => carLead(c, const [Text('RX | TX')], const Text('nothing here')));
      await show(t, page(), car: true);
      expect(find.text('RX | TX'), findsOneWidget);
      expect(t.getTopLeft(find.text('nothing here')).dx, greaterThan(t.getTopRight(find.text('RX | TX')).dx));
      await show(t, page(), car: false);
      expect(find.text('RX | TX'), findsNothing);
      expect(find.text('nothing here'), findsOneWidget);
    });

    testWidgets('a choice of few words: side by side, then rows as even as they go, else one under another', (t) async {
      Future<List<Rect>> cells(List<String> words) async {
        var picked = -1;
        final w = Seg<int>(items: [for (final (i, s) in words.indexed) (i, s)], value: 0, onChanged: (v) => picked = v);
        await show(t, CarSplit(side: [w], child: const SizedBox()), car: true);
        expect(t.takeException(), isNull);
        final at = [for (final s in words) t.getRect(find.ancestor(of: find.text(s.toUpperCase()), matching: find.byType(InkWell)))];
        for (final r in at) {
          expect(r.height, greaterThanOrEqualTo(carKeyH), reason: 'a finger\'s size');
        }
        await t.tap(find.text(words.last.toUpperCase()));
        expect(picked, words.length - 1);
        return at;
      }

      int rows(List<Rect> l) => {for (final r in l) r.top}.length;
      expect(rows(await cells(['RX', 'TX'])), 1);
      final five = await cells(['1h', '6h', '24h', '7d', '30d']);
      expect(rows(five), lessThanOrEqualTo(2));
      if (rows(five) == 2) expect([for (final r in five) r.top == five.first.top].where((x) => x).length, 3, reason: 'three and two, not four and one');
      expect(rows(await cells(['Everything', 'Remote ID', '5.8 GHz FPV', 'Rotor mic'])), 4);
    });
  });

  group('what opens over a page', () {
    testWidgets('one of a list: a box on a phone, keys in the panel at the side in a car', (t) async {
      for (final car in [false, true]) {
        String? got = 'none yet';
        await show(t, asks((c) async => got = await askOne<String>(c, 'Why', const [('a', 'Alpha', 'the first'), ('b', 'Bravo', null)], now: 'a')), car: car);
        await ask(t);
        expect(find.byType(SimpleDialog), car ? findsNothing : findsOneWidget);
        expect(find.byType(CarSheet), car ? findsOneWidget : findsNothing);
        await t.tap(find.text('Bravo'));
        await t.pumpAndSettle();
        expect(got, 'b');
        // closed without a word: nothing picked
        await ask(t);
        if (car) {
          await t.tap(find.byKey(const ValueKey('car-sheet-close')));
        } else {
          await t.tapAt(const Offset(10, 10));
        }
        await t.pumpAndSettle();
        expect(got, isNull);
        expect(find.text('Bravo'), findsNothing);
      }
    });

    testWidgets('the choices of a chip: its menu on a phone, big keys in the panel at the side in a car', (t) async {
      for (final car in [false, true]) {
        final got = <String>[];
        await show(
          t,
          Center(
            child: PickChip<String>(
              label: 'Node',
              value: '*',
              items: const [('*', 'All nodes'), ('a', 'Rover'), ('b', 'North ridge')],
              dots: (v) => v == 'a' ? C.red : null,
              onChanged: got.add,
            ),
          ),
          car: car,
        );
        await t.tap(find.byType(PickChip<String>));
        await t.pumpAndSettle();
        expect(find.byType(PopupMenuItem<String>), car ? findsNothing : findsNWidgets(3));
        expect(find.byType(CarSheet), car ? findsOneWidget : findsNothing);
        final truck = find.textContaining('Rover').last;
        final key = t.getRect(find.ancestor(of: truck, matching: find.byType(InkWell)).first);
        expect(key.height, greaterThanOrEqualTo(40.0), reason: '${car ? 'car' : 'phone'}: $key');
        expect(find.descendant(of: find.ancestor(of: truck, matching: find.byType(InkWell)).first, matching: find.byType(Dot)), findsOneWidget, reason: "a node's colour");
        await t.tap(truck);
        await t.pumpAndSettle();
        expect(got, ['a']);
        // opened and closed with nothing picked: nothing changed
        await t.tap(find.byType(PickChip<String>));
        await t.pumpAndSettle();
        await t.tapAt(const Offset(4, 4));
        await t.pumpAndSettle();
        expect(find.textContaining('North ridge'), findsNothing);
        expect(got, ['a']);
      }
    });

    testWidgets('a sheet: from below on a phone, at the side in a car, a touch beside it closes it', (t) async {
      for (final car in [false, true]) {
        await show(t, asks((c) => showSheet<void>(context: c, builder: (_) => const SizedBox(height: 200, child: Text('in it')))), car: car);
        await ask(t);
        expect(find.byType(BottomSheet), car ? findsNothing : findsOneWidget);
        expect(find.byType(CarSheet), car ? findsOneWidget : findsNothing);
        final at = t.getTopLeft(find.text('in it'));
        expect(at.dx, car ? greaterThan(radio.width * 0.3) : lessThan(phone.width * 0.5));
        await t.tapAt(car ? const Offset(20, 300) : const Offset(20, 20));
        await t.pumpAndSettle();
        expect(find.text('in it'), findsNothing);
      }
    });

    testWidgets('a box that is typed into: Flutter\'s own on a phone; in a car its keys beside it, above the keyboard', (t) async {
      for (final car in [false, true]) {
        var done = '';
        final field = TextEditingController();
        addTearDown(field.dispose);
        await show(
          t,
          asks(
            (c) => showDialog<void>(
              context: c,
              builder: (c) => AskBox(
                title: const Text('Its name'),
                content: Column(mainAxisSize: MainAxisSize.min, children: [TextField(controller: field), const SizedBox(height: 120, child: Text('what it is for'))]),
                actions: [
                  TextButton(onPressed: () => Navigator.pop(c), child: const Text('Leave it')),
                  TextButton(
                    onPressed: () {
                      done = field.text;
                      Navigator.pop(c);
                    },
                    child: const Text('Keep'),
                  ),
                ],
              ),
            ),
          ),
          car: car,
        );
        await ask(t);
        expect(find.byType(AlertDialog), car ? findsNothing : findsOneWidget);
        if (car) {
          expect(t.getTopLeft(find.text('Keep')).dy, lessThan(t.getTopLeft(find.text('Leave it')).dy), reason: 'the main one on top');
          expect(t.getTopLeft(find.text('Keep')).dx, greaterThan(t.getTopLeft(find.byType(TextField)).dx));
        }
        await t.enterText(find.byType(TextField), 'North lot');
        t.view.viewInsets = FakeViewPadding(bottom: (car ? radio : phone).height * 0.5);
        await t.pumpAndSettle();
        expect(t.takeException(), isNull);
        expect(t.getBottomLeft(find.text('Keep')).dy, lessThan((car ? radio : phone).height * 0.5), reason: 'over the keyboard');
        await t.tap(find.text('Keep'));
        t.view.resetViewInsets();
        await t.pumpAndSettle();
        expect(done, 'North lot');
      }
    });

    testWidgets('a toast: along the bottom on a phone, beside the keys in a car, over the figures of the drive page', (t) async {
      Future<Rect> toast({required bool car, bool drive = false}) async {
        await show(t, asks((c) => showToast(c, const SnackBar(content: Text('saved'), behavior: SnackBarBehavior.floating), drive: drive)), car: car);
        await t.tap(find.text('ask'));
        await t.pump();
        await t.pump(const Duration(seconds: 1));
        final r = t.getRect(find.ancestor(of: find.text('saved'), matching: find.byType(Material)).first);
        ScaffoldMessenger.of(t.element(find.text('ask'))).clearSnackBars();
        await t.pumpAndSettle();
        return r;
      }

      expect((await toast(car: false)).left, lessThan(20));
      final keys = carKeysW / carPages;
      expect((await toast(car: true)).left, greaterThanOrEqualTo(keys));
      final w = radio.width; // (the drive page's own measure)
      expect((await toast(car: true, drive: true)).left, greaterThanOrEqualTo((w - carPanelW(w)) / carPages), reason: 'never over the map');
    });

    testWidgets('a toast in a car goes with the screen it was placed on: half of it given away, the layout put off', (t) async {
      for (final change in <String, void Function()>{
        'half the screen': () => t.view.physicalSize = Size(t.view.physicalSize.width / 2, t.view.physicalSize.height),
        'a phone again': () => CarScreen.I.wear(false),
      }.entries) {
        await show(t, asks((c) => showToast(c, const SnackBar(content: Text('saved')), drive: true)), car: true);
        await t.tap(find.text('ask'));
        await t.pump();
        await t.pump(const Duration(seconds: 1));
        expect(find.text('saved'), findsOneWidget);
        change.value();
        await t.pump();
        expect(find.text('saved'), findsNothing, reason: change.key);
        expect(t.takeException(), isNull, reason: change.key);
        await t.pumpAndSettle();
      }
    });

    for (final car in const [false, true]) {
      testWidgets('a toast with a key on it goes by itself too, in its own time (${car ? 'a car' : 'a phone'})', (t) async {
        var again = 0;
        void say(BuildContext c) => showToast(
          c,
          SnackBar(content: const Text('stopped'), duration: const Duration(seconds: 8), action: SnackBarAction(label: 'Again', onPressed: () => again++)),
        );
        await show(t, asks(say), car: car);
        await t.tap(find.text('ask'));
        await t.pump();
        await t.pump(const Duration(milliseconds: 500));
        await t.pump(const Duration(seconds: 6));
        expect(find.text('Again').hitTestable(), findsOneWidget, reason: 'time to read it and to touch it');
        await t.pump(const Duration(seconds: 2));
        await t.pumpAndSettle();
        expect(find.text('stopped'), findsNothing);
        await t.tap(find.text('ask'));
        await t.pumpAndSettle();
        await t.tap(find.text('Again'));
        await t.pumpAndSettle();
        expect((again, find.text('stopped').evaluate().length), (1, 0));
      });
    }
  });

  test('an alert\'s channel: without a card while the car layout shows it itself', () {
    expect(Sounds.channelOf(Sfx.hit, 100, true), isNot(Sounds.channelOf(Sfx.hit, 100, true, card: false)));
    expect(Sounds.channelOf(Sfx.hit, 100, true, card: false), '${Sounds.channelOf(Sfx.hit, 100, true)}_c');
  });

  test('where it runs, in its words: a phone, a car radio', () {
    addTearDown(() => CarScreen.I.facts = const CarFacts());
    expect((thisMachine, theMachine, machineCap, thisApp), ('this phone', 'the phone', 'Phone', 'the phone app'));
    CarScreen.I.wear(true); // (a phone in a mount is a phone all the same)
    expect(thisMachine, 'this phone');
    CarScreen.I.wear(false);
    CarScreen.I.facts = const CarFacts(battery: false, wide: true);
    expect((thisMachine, theMachine, machineCap, thisApp), ('this car radio', 'the car radio', 'Car radio', 'the car radio app'));
  });
}
