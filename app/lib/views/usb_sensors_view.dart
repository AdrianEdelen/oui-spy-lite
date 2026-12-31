import 'dart:async';
import 'dart:io';
import 'package:flutter/services.dart';
import '../data/lidar.dart';
import '../main.dart' show ReconPage;
import 'pluto_direct.dart';
import 'package:flutter/material.dart';

import '../data/desk.dart' show thisMachine;
import '../theme.dart';
import 'lidar_view.dart';

class UsbSensorsPane extends StatefulWidget {
  const UsbSensorsPane({super.key});

  @override
  State<UsbSensorsPane> createState() => _UsbSensorsState();
}

class _UsbSensorsState extends State<UsbSensorsPane> {
  Timer? timer;
  bool pending = false;
  List<Map>? devices;
  String? failure;
  @override
  void initState() {
    super.initState();
    if (Platform.isAndroid) {
      refresh();
      timer = Timer.periodic(const Duration(seconds: 1), (_) => refresh());
    }
  }

  Future<void> refresh() async {
    if (pending ||
        devices != null && ModalRoute.of(context)?.isCurrent == false) {
      return;
    }
    pending = true;
    try {
      final list =
          await const MethodChannel(
            'ouispy/pluto_usb',
          ).invokeListMethod<Map>('inventory') ??
          [];
      if (mounted &&
          (failure != null || devices.toString() != list.toString())) {
        setState(() {
          devices = list;
          failure = null;
        });
      }
    } catch (_) {
      if (mounted && failure == null) {
        setState(() => failure = 'USB status unavailable');
      }
    } finally {
      pending = false;
    }
  }

  @override
  void dispose() {
    timer?.cancel();
    super.dispose();
  }

  @override
  Widget build(BuildContext context) {
    final list = devices ?? const <Map>[];
    final pluto = list
        .where((d) => d['vid'] == 0x0456 && d['pid'] == 0xb673)
        .firstOrNull;
    final lidar = list.any((d) => lidarAdapter(d['vid'] as int?));
    final storage = list.any((d) => d['storage'] == true);
    final status = pluto == null
        ? (storage
              ? 'USB storage detected. No supported Pluto ID.'
              : 'Connect Pluto to this device by USB')
        : pluto['iio'] == true
        ? 'USB radio interface detected'
        : 'Pluto detected. USB IIO interface missing.';
    final line = 18 * MediaQuery.textScalerOf(context).scale(14) / 14;
    return LayoutBuilder(
      builder: (context, box) {
        final lines = box.maxHeight / line;
        final head = lines >= 9, about = lines >= 12, foot = lines >= 14;
        return ListView(
          padding: EdgeInsets.only(top: head ? 0 : 10, bottom: 16),
          children: [
            Group(
              title: head ? 'USB sensors' : null,
              icon: Ph.usb,
              children: [
                if (!Platform.isAndroid || lidar || failure != null)
                  LidarRow(about: about),
                if (directPlutoSupported)
                  Tile(
                    icon: Ph.radio,
                    color: pluto != null ? C.cyan : C.muted,
                    title: 'Pluto SDR',
                    subtitle: Text(failure ?? status, style: T.meta),
                    trailing: const Icon(
                      Ph.caretRight,
                      size: 15,
                      color: C.silkMark,
                    ),
                    onTap: () => Navigator.of(context).push(
                      MaterialPageRoute<void>(
                        builder: (_) => const ReconPage(
                          title: 'USB SDR',
                          body: PlutoDirect(),
                        ),
                      ),
                    ),
                  ),
                if (Platform.isAndroid &&
                    devices != null &&
                    pluto == null &&
                    !lidar)
                  Padding(
                    padding: const EdgeInsets.all(12),
                    child: Text(
                      list.isEmpty
                          ? 'No USB devices attached'
                          : list
                                .map(
                                  (d) => [d['vid'], d['pid']]
                                      .map(
                                        (n) => (n as int)
                                            .toRadixString(16)
                                            .padLeft(4, '0'),
                                      )
                                      .join(':'),
                                )
                                .join('  '),
                      style: T.code,
                    ),
                  ),
              ],
            ),
            if (foot)
              Padding(
                padding: const EdgeInsets.fromLTRB(20, 0, 20, 0),
                child: Text(
                  'Each works on $thisMachine\'s own USB port, with a board or without one.',
                  style: T.meta,
                ),
              ),
          ],
        );
      },
    );
  }
}
