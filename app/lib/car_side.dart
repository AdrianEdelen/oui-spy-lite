// A page of the app on a car's screen (views/car_view.dart), which is low and wide where a phone is
// tall: the controls a phone stacks over a list stand in a column beside it ([CarSplit]), and the list
// has the screen's whole height. The shared switches, chips, buttons and strips (theme.dart,
// views/common.dart) lay themselves out for that column ([CarSide]): keys a finger finds at arm's
// length, as many side by side as fit at their full width. On a phone and a desktop nothing of this
// is there.
import 'dart:math' as math;

import 'package:flutter/material.dart';
import 'package:flutter/rendering.dart';

import 'data/car_screen.dart';

/// How tall a key in the column is.
const carKeyH = 42.0;

/// Where a toast goes on a car's screen: beside the keys, never over them; one of the [drive] page's own
/// (whose measures are its [context]'s) over its figures, never over the map; over the keyboard while that
/// is up. Null anywhere else: where it always was.
EdgeInsets? carToast(BuildContext context, {bool drive = false}) {
  if (!CarScreen.I.on) return null;
  // the screen's own, from over the pages, whoever asks: the drive page is drawn smaller than they are, and a page is
  // told of no keyboard (it ends above it by itself)
  final over = Navigator.maybeOf(context, rootNavigator: true)?.context ?? context;
  final s = MediaQuery.sizeOf(over) * carPages;
  final typed = MediaQuery.viewInsetsOf(over).bottom;
  if (s.width < s.height) return EdgeInsets.fromLTRB(10, 0, 10, math.max(typed, carKeysH / carPages) + 10);
  return EdgeInsets.fromLTRB((drive ? s.width - carPanelW(s.width) : carKeysW) / carPages + 10, 0, 10, typed + 10);
}

/// A toast on a car's screen stands where the screen had room for it as it came ([carToast]). One that changes under it
/// (half of it given to the navigation, the car layout put off) takes it down, there and then.
class CarToast with WidgetsBindingObserver {
  CarToast(this._of, SnackBarController shown) : _size = _now {
    WidgetsBinding.instance.addObserver(this);
    CarScreen.I.addListener(_look);
    shown.closed.whenComplete(_over);
  }

  final ScaffoldMessengerState _of;
  final Size _size;
  bool _up = true;
  static Size get _now => WidgetsBinding.instance.platformDispatcher.implicitView?.physicalSize ?? Size.zero;

  void _over() {
    if (!_up) return;
    _up = false;
    WidgetsBinding.instance.removeObserver(this);
    CarScreen.I.removeListener(_look);
  }

  void _look() {
    if (!_up || (CarScreen.I.on && _now == _size)) return;
    _over();
    if (_of.mounted) _of.removeCurrentSnackBar();
  }

  @override
  void didChangeMetrics() => _look();
}

typedef SnackBarController = ScaffoldFeatureController<SnackBar, SnackBarClosedReason>;

/// Over a page of a car's screen being typed into, the radio's keyboard up: half of its height is left. No
/// alert lies over it meanwhile, and an empty page says its words without its picture.
class CarTyping extends InheritedWidget {
  const CarTyping({super.key, required this.on, required super.child});
  final bool on;
  static bool of(BuildContext context) => context.dependOnInheritedWidgetOfExactType<CarTyping>()?.on ?? false;
  @override
  bool updateShouldNotify(CarTyping oldWidget) => on != oldWidget.on;
}

/// How the app asks for dates: by the calendar, with a key to type them instead; on a car's screen by the
/// calendar alone (Flutter's own typed one does not fit a low screen).
DatePickerEntryMode get datesBy => CarScreen.I.on ? DatePickerEntryMode.calendarOnly : DatePickerEntryMode.calendar;

/// What the pages on view have along their foot that a finger wants (a conversation's box, a map's keys):
/// an alert's strip (car_view.dart) stands over it, never on it.
class CarFeet {
  final _of = <Object, double>{};
  final height = ValueNotifier<double>(0);
  void say(Object who, double h) {
    h > 0 ? _of[who] = h : _of.remove(who);
    height.value = _of.values.fold(0, math.max);
  }
}

/// Over the pages whose feet [feet] keeps.
class CarFeetOf extends InheritedWidget {
  const CarFeetOf({super.key, required this.feet, required super.child});
  final CarFeet feet;
  static CarFeet? of(BuildContext context) => context.dependOnInheritedWidgetOfExactType<CarFeetOf>()?.feet;
  @override
  bool updateShouldNotify(CarFeetOf oldWidget) => feet != oldWidget.feet;
}

/// Round such a thing, down to the page's foot: says how tall it is while it is on view. On a phone and a
/// desktop only its child.
class CarFoot extends StatefulWidget {
  const CarFoot({super.key, required this.child});
  final Widget child;
  @override
  State<CarFoot> createState() => _CarFootState();
}

class _CarFootState extends State<CarFoot> {
  CarFeet? _feet;
  bool _shown = true;

  void _say() => WidgetsBinding.instance.addPostFrameCallback((_) {
    if (mounted) _feet?.say(this, _shown ? context.size?.height ?? 0 : 0);
  });

  @override
  void didChangeDependencies() {
    super.didChangeDependencies();
    _feet = CarFeetOf.of(context);
    _shown = TickerMode.valuesOf(context).enabled; // (a tab behind the one on view)
    if (_feet != null) _say();
  }

  @override
  void dispose() {
    final feet = _feet;
    if (feet != null) WidgetsBinding.instance.addPostFrameCallback((_) => feet.say(this, 0));
    super.dispose();
  }

  @override
  Widget build(BuildContext context) => _feet == null
      ? widget.child
      : NotificationListener<SizeChangedLayoutNotification>(
          onNotification: (_) {
            _say();
            return false;
          },
          child: SizeChangedLayoutNotifier(child: widget.child),
        );
}

/// Over what stands in the column beside a list on a car's screen.
class CarSide extends InheritedWidget {
  const CarSide({super.key, required super.child});
  static bool of(BuildContext context) => context.dependOnInheritedWidgetOfExactType<CarSide>() != null;
  @override
  bool updateShouldNotify(CarSide oldWidget) => false;
}

/// Over what stands beside that column: the panels reach nearer the edges, the room being narrower.
class CarList extends InheritedWidget {
  const CarList({super.key, required super.child});
  static bool of(BuildContext context) => context.dependOnInheritedWidgetOfExactType<CarList>() != null;
  @override
  bool updateShouldNotify(CarList oldWidget) => false;
}

/// [m] as a panel has it where it stands: none in a car's column (the column spaces its keys), less at the
/// sides beside it.
EdgeInsets carMargin(BuildContext context, EdgeInsets m) => CarSide.of(context)
    ? EdgeInsets.zero
    : (CarList.of(context) ? m.copyWith(left: math.min(m.left, 8), right: math.min(m.right, 8)) : m);

/// A page on a car's low, wide screen: its controls ([side]) in a column at the left, [child] beside
/// them with all of the height. Where a page has the room of a phone's ([of] says no: a phone, a
/// desktop, a car's screen built upright) it lays itself out as ever.
class CarSplit extends StatefulWidget {
  const CarSplit({super.key, required this.side, required this.child, this.narrow = false, this.sideW});
  final List<Widget> side;
  final Widget child;

  /// [child] is a picture (video, a spectrum), which wants the room: a slimmer column, of keys alone.
  final bool narrow;

  /// The column's width where the page knows it better (a picture's shape).
  final double? sideW;

  static bool of(BuildContext context) => _fits(MediaQuery.sizeOf(context));

  /// The same, asked by what builds a page whole, its keys ([carKeysW]) and all.
  static bool ofPage(BuildContext context) {
    final s = MediaQuery.sizeOf(context);
    return _fits(s.width > s.height ? Size(s.width - carKeysW / carPages, s.height) : s);
  }

  static bool _fits(Size s) => CarScreen.I.on && s.width >= 480 && s.width > s.height * 1.15;

  /// How wide the column is on a page [w] wide.
  static double sideOf(double w, {bool narrow = false}) => narrow ? (w * 0.3).clamp(198.0, 240.0) : (w * 0.36).clamp(200.0, 300.0);

  @override
  State<CarSplit> createState() => _CarSplitState();
}

/// [page], an empty one, where its list would be: on a car's screen its keys ([lead]) stand in the column all
/// the same. With them gone there would be no way from one half of a page to the other.
Widget carLead(BuildContext context, List<Widget> lead, Widget page) =>
    lead.isEmpty || !CarSplit.of(context) ? page : CarSplit(side: lead, child: page);

class _CarSplitState extends State<CarSplit> {
  final _sc = ScrollController();

  @override
  void dispose() {
    _sc.dispose();
    super.dispose();
  }

  @override
  Widget build(BuildContext context) => LayoutBuilder(
    builder: (context, box) {
      final w = widget.sideW ?? CarSplit.sideOf(box.maxWidth, narrow: widget.narrow);
      final mq = MediaQuery.of(context);
      return Row(
        crossAxisAlignment: CrossAxisAlignment.stretch,
        children: [
          SizedBox(
            width: w,
            child: CarSide(
              child: ListView(
                controller: _sc,
                primary: false,
                padding: const EdgeInsets.fromLTRB(10, 8, 10, 10),
                children: [
                  for (final (i, c) in widget.side.indexed) ...[if (i > 0) const SizedBox(height: 8), c],
                ],
              ),
            ),
          ),
          const VerticalDivider(width: 1, thickness: 1),
          Expanded(
            // told the room it has, as a page beside the keys is
            child: CarList(
              child: MediaQuery(data: mq.copyWith(size: Size(box.maxWidth - w - 1, mq.size.height)), child: widget.child),
            ),
          ),
        ],
      );
    },
  );
}

/// Keys in rows as wide as the room: as many in each as fit at their own widths, the row then filled,
/// each key as much wider as the next, all a finger's height ([carKeyH]) or taller.
class CarWrap extends MultiChildRenderObjectWidget {
  const CarWrap({super.key, this.gap = 7, required super.children});
  final double gap;

  @override
  RenderCarWrap createRenderObject(BuildContext context) => RenderCarWrap(gap);

  @override
  void updateRenderObject(BuildContext context, RenderCarWrap renderObject) => renderObject.gap = gap;
}

class CarWrapData extends ContainerBoxParentData<RenderBox> {}

class RenderCarWrap extends RenderBox with ContainerRenderObjectMixin<RenderBox, CarWrapData>, RenderBoxContainerDefaultsMixin<RenderBox, CarWrapData> {
  RenderCarWrap(this._gap);
  double _gap;
  set gap(double v) {
    if (v == _gap) return;
    _gap = v;
    markNeedsLayout();
  }

  @override
  void setupParentData(RenderBox child) {
    if (child.parentData is! CarWrapData) child.parentData = CarWrapData();
  }

  /// Each row of a room [w] wide: its keys with their widths, and its height.
  List<(List<(RenderBox, double)>, double)> _rows(double w) {
    final out = <(List<(RenderBox, double)>, double)>[];
    var row = <(RenderBox, double)>[];
    var used = 0.0;
    void close() {
      if (row.isEmpty) return;
      final more = math.max(0.0, w - used) / row.length;
      final keys = [for (final (c, cw) in row) (c, cw + more)];
      var h = carKeyH;
      for (final (c, cw) in keys) {
        h = math.max(h, c.getMaxIntrinsicHeight(cw));
      }
      out.add((keys, h));
      row = [];
      used = 0;
    }

    for (var c = firstChild; c != null; c = childAfter(c)) {
      final cw = math.min(w, c.getMaxIntrinsicWidth(double.infinity).ceilToDouble());
      if (row.isNotEmpty && used + _gap + cw > w) close();
      used += (row.isEmpty ? 0 : _gap) + cw;
      row.add((c, cw));
    }
    close();
    return out;
  }

  double _heightAt(double w) {
    final rows = _rows(w);
    return rows.fold(0.0, (h, r) => h + r.$2) + math.max(0, rows.length - 1) * _gap;
  }

  @override
  double computeMinIntrinsicWidth(double height) {
    var w = 0.0;
    for (var c = firstChild; c != null; c = childAfter(c)) {
      w = math.max(w, c.getMaxIntrinsicWidth(double.infinity));
    }
    return w;
  }

  @override
  double computeMaxIntrinsicWidth(double height) {
    var w = 0.0;
    for (var c = firstChild; c != null; c = childAfter(c)) {
      w += c.getMaxIntrinsicWidth(double.infinity) + (w == 0 ? 0 : _gap);
    }
    return w;
  }

  @override
  double computeMinIntrinsicHeight(double width) => _heightAt(width);

  @override
  double computeMaxIntrinsicHeight(double width) => _heightAt(width);

  @override
  Size computeDryLayout(covariant BoxConstraints constraints) => constraints.constrain(Size(constraints.maxWidth, _heightAt(constraints.maxWidth)));

  @override
  void performLayout() {
    final w = constraints.maxWidth;
    var y = 0.0;
    for (final (i, (row, h)) in _rows(w).indexed) {
      if (i > 0) y += _gap;
      var x = 0.0;
      for (final (c, cw) in row) {
        c.layout(BoxConstraints.tightFor(width: cw, height: h));
        (c.parentData! as CarWrapData).offset = Offset(x, y);
        x += cw + _gap;
      }
      y += h;
    }
    size = constraints.constrain(Size(w, y));
  }

  @override
  bool hitTestChildren(BoxHitTestResult result, {required Offset position}) => defaultHitTestChildren(result, position: position);

  @override
  void paint(PaintingContext context, Offset offset) => defaultPaint(context, offset);
}
