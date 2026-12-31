import 'package:flutter/services.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/car_screen.dart';

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();
  const channel = MethodChannel('ouispy/perm');
  final messenger = TestDefaultBinaryMessengerBinding.instance.defaultBinaryMessenger;
  tearDown(() => messenger.setMockMethodCallHandler(channel, null));

  for (final opened in [true, false]) {
    test('one Android Auto settings request returns $opened', () async {
      final calls = <String>[];
      messenger.setMockMethodCallHandler(channel, (call) async {
        calls.add(call.method);
        return opened;
      });
      expect(await CarScreen.I.openAutoSettings(), opened);
      expect(calls, ['openAutoSettings']);
    });
  }

  test('the phone can decline the shortcut', () async {
    messenger.setMockMethodCallHandler(channel, (_) async => throw PlatformException(code: 'unavailable'));
    expect(await CarScreen.I.openAutoSettings(), isFalse);
  });

  test('missing platform handler falls back to manual instructions', () async {
    expect(await CarScreen.I.openAutoSettings(), isFalse);
  });
}
