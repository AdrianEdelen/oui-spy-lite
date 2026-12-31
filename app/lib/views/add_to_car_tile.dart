import 'package:flutter/material.dart';

import '../data/add_to_car.dart';
import '../theme.dart';

/// Settings > Car on the Mac and Linux apps: puts the phone app on a phone plugged in by cable, so Android Auto lists it
/// (add_to_car.dart).
class AddToCarTile extends StatelessWidget {
  const AddToCarTile({super.key, this.car});
  final AddToCar? car;

  @override
  Widget build(BuildContext context) {
    final a = car ?? AddToCar.I;
    return ListenableBuilder(
      listenable: a,
      builder: (context, _) {
        final colour = switch (a.step) {
          CarStep.done => C.green,
          CarStep.failed => C.red,
          _ => C.accent,
        };
        return Tile(
          icon: Ph.car,
          color: colour,
          title: 'ADD TO CAR',
          subtitle: Column(
            crossAxisAlignment: CrossAxisAlignment.start,
            children: [
              Text(a.says, style: T.meta),
              if (a.part != null) ...[const SizedBox(height: 6), LinearProgressIndicator(value: a.part, color: C.accent, backgroundColor: C.line)],
            ],
          ),
          onTap: a.busy ? null : a.run,
        );
      },
    );
  }
}
