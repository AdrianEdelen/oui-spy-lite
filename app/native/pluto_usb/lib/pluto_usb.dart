library;

import 'dart:async';
import 'dart:isolate';
import 'dart:typed_data';

typedef AirRequest = ({int gain, int generation});
typedef AirBatch = ({
  AirRequest request,
  Uint8List messages,
  int samples,
  Uint8List plot,
});
typedef AudioRequest = ({Tuning tuning, int mode});
typedef AudioBatch = ({AudioRequest request, Uint8List pcm, Spectrum plot});
typedef Tuning = ({int hz, int rate, int gain, int bins});
typedef Spectrum = ({Uint8List bins, List<int> meta, Tuning requested});

Future<void> plutoWorker((SendPort, int) arg) async {
  final (ui, _) = arg;
  final commands = ReceivePort();
  ui.send(commands.sendPort);
  ui.send('Pluto SDR is not included in OUI-SPY Lite');
  commands.close();
  ui.send(null);
}

Future<void> benchWorker((SendPort, int, int, int) args) async {
  final (ui, _, _, _) = args;
  ui.send('Pluto TX is not included in OUI-SPY Lite');
}
