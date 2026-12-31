// Every test as the app runs: the Keystore-wrapped store (flutter_secure_storage) answers, in
// memory. The settings read their logins from it (lib/data/secrets.dart); with nothing to answer,
// a widget test's read would wait forever. A test that cares sets its own values.
import 'dart:async';

import 'package:flutter_secure_storage/flutter_secure_storage.dart';

Future<void> testExecutable(FutureOr<void> Function() testMain) async {
  FlutterSecureStorage.setMockInitialValues({});
  await testMain();
}
