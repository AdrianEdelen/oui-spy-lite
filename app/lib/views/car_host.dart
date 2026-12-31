import 'package:flutter/widgets.dart';

import '../data/car_screen.dart';

/// The host can move its own BACK button while a page is open, even when
/// the screen size stays the same. Rebuild just the widgets reserving space.
class CarHost extends InheritedNotifier<Listenable> {
  CarHost({super.key, required super.child}) : super(notifier: CarScreen.I.hostLayout);

  static CarScreen of(BuildContext context) {
    context.dependOnInheritedWidgetOfExactType<CarHost>();
    return CarScreen.I;
  }
}
