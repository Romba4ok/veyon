// Вид режима «Управление»: панель у края экрана поверх трансляции, меню «Ввод», пульт слайдов, язычок свёрнутой панели.
// Только вид: жесты, сеанс и события - в control.dart и control_layer.dart. Оформление - из ui.dart.
// Касания панели, меню и ручки до ПК не доходят: панель лежит в стеке выше слоя касаний и забирает их себе.
import 'dart:math' as math;

import 'package:flutter/gestures.dart';
import 'package:flutter/material.dart';

import 'ui.dart';

/// Край, у которого живёт панель. Запоминается между запусками (control_layer.dart).
enum DockEdge { bottom, left, right }

DockEdge dockEdgeFrom(String? s) => DockEdge.values.firstWhere((e) => e.name == s, orElse: () => DockEdge.bottom);

/// Что открыто над панелью: три кнопки «Ввода», один из его разделов или сведения о подключении (info).
enum CtlMenu { input, keys, combos, text, info }

const _menuTitles = {CtlMenu.keys: 'Клавиши', CtlMenu.combos: 'Сочетания клавиш', CtlMenu.text: 'Ввести текст'};

/// Размер кнопки - доля экрана в пикселях (4,5% короткой стороны: 49 пикселей на доске 1920x1080), а не точки:
/// доски сообщают плотность как попало, и в точках кнопка на одной доске выходила вдвое крупнее, чем на другой.
/// Не меньше 36 точек - на телефоне это всё ещё палец. Считается без общего увеличения доски (adaptiveScale):
/// панель рисуется в [_Unscaled]. Между кнопками 8.
class DockMetrics {
  DockMetrics(Size s) : b = (s.shortestSide * 0.045).clamp(36.0, 56.0); // доля экрана от плотности не зависит
  final double b;
  static const gap = 8.0;
  double get font => (b * 0.3).clamp(12.0, 16.0).roundToDouble();
  double get small => (b * 0.25).clamp(11.0, 14.0).roundToDouble();
  double get icon => (b * 0.45).roundToDouble();
}

double _textW(String s, double size) =>
    (TextPainter(text: TextSpan(text: s, style: T.button.copyWith(fontSize: size)), textDirection: TextDirection.ltr, maxLines: 1)..layout()).width;

/// Кнопка панели: светлая на тёмном, выбранная - оранжевая. [stacked] - значок над подписью (боковая панель).
class _Btn extends StatelessWidget {
  const _Btn({
    super.key,
    required this.m,
    required this.onTap,
    this.label,
    this.icon,
    this.iconAfter = false,
    this.selected = false,
    this.stacked = false,
    this.width,
    this.height,
    this.tip,
  });
  final DockMetrics m;
  final VoidCallback onTap;
  final String? label, tip;
  final IconData? icon;
  final bool iconAfter, selected, stacked;
  final double? width, height;

  @override
  Widget build(BuildContext context) {
    final ic = icon == null ? null : Icon(icon, size: stacked ? m.icon * 0.9 : m.icon, color: Colors.white);
    final tx = label == null
        ? null
        : Text(label!, maxLines: 1, softWrap: false, overflow: TextOverflow.fade, style: T.button.copyWith(fontSize: stacked ? m.small : m.font, color: Colors.white));
    final space = stacked ? const SizedBox(height: 2) : const SizedBox(width: 8);
    final kids = <Widget>[
      if (ic != null && !iconAfter) ic,
      if (ic != null && tx != null && !iconAfter) space,
      if (tx != null) Flexible(child: tx),
      if (ic != null && tx != null && iconAfter) space,
      if (ic != null && iconAfter) ic,
    ];
    final shape = RoundedRectangleBorder(
      borderRadius: BorderRadius.circular(Radii.md),
      side: selected ? const BorderSide(color: C.primary, width: 2) : BorderSide.none,
    );
    Widget btn = Material(
      color: selected ? C.action : Colors.white.withValues(alpha: 0.14),
      shape: shape,
      child: InkWell(
        customBorder: shape,
        onTap: onTap,
        child: ConstrainedBox(
          constraints: BoxConstraints(minWidth: width ?? m.b, minHeight: height ?? m.b),
          child: Padding(
            padding: EdgeInsets.symmetric(horizontal: stacked || label == null ? 4 : 14),
            child: stacked
                ? Column(mainAxisSize: MainAxisSize.min, mainAxisAlignment: MainAxisAlignment.center, children: kids)
                : Row(mainAxisSize: MainAxisSize.min, mainAxisAlignment: MainAxisAlignment.center, children: kids),
          ),
        ),
      ),
    );
    if (width != null) btn = SizedBox(width: width, child: btn);
    return Semantics(button: true, selected: selected, label: tip ?? label, excludeSemantics: true, child: btn);
  }
}

BoxDecoration _panelBox([double r = Radii.lg]) => BoxDecoration(
      color: C.ink.withValues(alpha: 0.92),
      borderRadius: BorderRadius.circular(r),
      border: Border.all(color: Colors.white.withValues(alpha: 0.1)),
      boxShadow: const [BoxShadow(color: Color(0x33000000), blurRadius: 12, offset: Offset(0, 2))],
    );

class _Live extends StatelessWidget {
  const _Live();
  static const size = 10.0;
  @override
  Widget build(BuildContext context) => Container(
        width: size,
        height: size,
        decoration: BoxDecoration(color: C.success, shape: BoxShape.circle, border: Border.all(color: Colors.white.withValues(alpha: 0.6), width: 1.5)),
      );
}

/// Перетаскивание ручки забирает касание сразу, не дожидаясь порога: иначе его перехватывает прокрутка меню или стола.
class _EagerPan extends PanGestureRecognizer {
  @override
  void addAllowedPointer(PointerDownEvent event) {
    super.addAllowedPointer(event);
    resolve(GestureDisposition.accepted);
  }
}

/// Панель управления ПК у края экрана. Положение, режим и открытое меню хранит control_layer.dart;
/// сама панель ведёт только перетаскивание за ручку и в конце сообщает новый край через [onEdge].
class ControlDock extends StatefulWidget {
  const ControlDock({
    super.key,
    required this.title,
    required this.edge,
    required this.touchpad,
    required this.menu,
    required this.slides,
    required this.collapsed,
    required this.onEdge,
    required this.onTouchpad,
    required this.onMenu,
    required this.onSlides,
    required this.onCollapsed,
    required this.onKey,
    required this.onCombo,
    required this.onText,
    this.quality = '',
    this.onChangeHost,
  });
  final String title; // имя ПК: индикатор подключения
  final String quality; // как передаётся картинка: «1280×720 · 30 к/с»
  final VoidCallback? onChangeHost; // «Сменить компьютер» из сведений о подключении
  final DockEdge edge;
  final bool touchpad, slides, collapsed;
  final CtlMenu? menu;
  final ValueChanged<DockEdge> onEdge;
  final ValueChanged<bool> onTouchpad, onSlides, onCollapsed;
  final ValueChanged<CtlMenu?> onMenu;
  final ValueChanged<String> onKey; // имя клавиши ПК: ESC, ENTER, LEFT, F5...
  final ValueChanged<List<String>> onCombo;
  final void Function(String prev, String next) onText; // разницу в события превращает control.dart

  @override
  State<ControlDock> createState() => _ControlDockState();
}

class _ControlDockState extends State<ControlDock> {
  Offset? _start, _finger; // перетаскивание за ручку: где начали и где палец сейчас (в координатах слоя)
  Size _area = Size.zero;

  Offset _local(Offset global) => (context.findRenderObject()! as RenderBox).globalToLocal(global);

  /// Ближайший к пальцу край: левый, правый или нижний.
  DockEdge _nearest(Offset p) {
    final d = {DockEdge.left: p.dx, DockEdge.right: _area.width - p.dx, DockEdge.bottom: _area.height - p.dy};
    return d.entries.reduce((a, b) => a.value <= b.value ? a : b).key;
  }

  Widget _handle(DockMetrics m, double w) => Semantics(
        label: 'Переместить панель к другому краю',
        child: RawGestureDetector(
          key: const Key('dock-handle'),
          behavior: HitTestBehavior.opaque,
          gestures: {
            _EagerPan: GestureRecognizerFactoryWithHandlers<_EagerPan>(
              _EagerPan.new,
              (r) => r
                ..onStart = (d) {
                  widget.onMenu(null);
                  setState(() => _start = _finger = _local(d.globalPosition));
                }
                ..onUpdate = ((d) => setState(() => _finger = _local(d.globalPosition)))
                ..onEnd = ((_) => _drop())
                ..onCancel = _drop,
            ),
          },
          child: SizedBox(
            width: w,
            height: m.b,
            child: Icon(widget.edge == DockEdge.bottom ? Icons.drag_indicator_rounded : Icons.drag_handle_rounded, size: m.icon, color: Colors.white.withValues(alpha: 0.7)),
          ),
        ),
      );

  void _drop() {
    final s = _start, f = _finger;
    setState(() => _start = _finger = null);
    if (s != null && f != null && (f - s).distance > 24) widget.onEdge(_nearest(f)); // простое касание ручки панель не двигает
  }

  // ---------- панель ----------

  /// Уровень сжатия нижней панели: 0 - всё с подписями и имя ПК, 1 - без имени, 2 - «Ввод»/«Слайды» значками, 3 - всё значками, 4 - и в две строки.
  int _level(DockMetrics m, double avail) {
    double labeled(String s) => m.icon + 8 + _textW(s, m.font) + 28;
    const g = DockMetrics.gap;
    final fixed = 20 + m.b + g + m.b + g + m.b; // поля, ручка, индикатор, свернуть
    final mode = labeled('Касание') + g + labeled('Тачпад') + 8;
    final acts = labeled('Ввод') + g + labeled('Слайды');
    final name = math.min(math.max(_textW(widget.title, m.small), _textW(widget.quality, m.small)) + 8, 180.0);
    if (fixed + mode + g + acts + g + name <= avail) return 0;
    if (fixed + mode + g + acts + g <= avail) return 1;
    if (fixed + mode + g + 2 * m.b + 2 * g <= avail) return 2;
    if (fixed + 2 * m.b + 2 * g + 8 + 2 * m.b + 2 * g <= avail) return 3;
    return 4; // всё значками и в две строки
  }

  List<Widget> _items(DockMetrics m, bool vertical, int level, double sideW, {bool grid = false}) {
    final w = widget;
    final stacked = vertical;
    final bw = vertical ? sideW : null;
    String? lab(String s, int hideFrom) => vertical || level < hideFrom ? s : null;
    final collapseIcon = switch (w.edge) {
      DockEdge.bottom => Icons.keyboard_arrow_down_rounded,
      DockEdge.left => Icons.chevron_left_rounded,
      DockEdge.right => Icons.chevron_right_rounded,
    };
    final mode = Container(
      padding: const EdgeInsets.all(4),
      decoration: BoxDecoration(color: Colors.white.withValues(alpha: 0.06), borderRadius: BorderRadius.circular(Radii.md + 4)),
      child: Flex(
        direction: vertical && !grid ? Axis.vertical : Axis.horizontal,
        mainAxisSize: MainAxisSize.min,
        children: [
          _Btn(key: const Key('mode-touch'), m: m, stacked: stacked, width: bw == null ? null : bw - 8, icon: Icons.touch_app_rounded, label: lab('Касание', 3), tip: 'Касание: нажатие доски - щелчок в этом месте', selected: !w.touchpad, onTap: () => w.onTouchpad(false)),
          const SizedBox(width: DockMetrics.gap, height: DockMetrics.gap),
          _Btn(key: const Key('mode-pad'), m: m, stacked: stacked, width: bw == null ? null : bw - 8, icon: Icons.mouse_outlined, label: lab('Тачпад', 3), tip: 'Тачпад: палец двигает указатель', selected: w.touchpad, onTap: () => w.onTouchpad(true)),
        ],
      ),
    );
    // индикатор подключения - кнопка: имя ПК, качество картинки, «Сменить компьютер»
    final infoOpen = w.menu == CtlMenu.info;
    final full = !vertical && level == 0;
    final live = Semantics(
      button: true,
      selected: infoOpen,
      label: 'Подключено: ${w.title}${w.quality.isEmpty ? '' : ', ${w.quality}'}. Сведения и смена компьютера',
      excludeSemantics: true,
      child: Material(
        key: const Key('dock-info'),
        color: infoOpen ? Colors.white.withValues(alpha: 0.18) : Colors.transparent,
        borderRadius: BorderRadius.circular(Radii.md),
        child: InkWell(
          borderRadius: BorderRadius.circular(Radii.md),
          onTap: () => w.onMenu(infoOpen ? null : CtlMenu.info),
          child: ConstrainedBox(
            constraints: BoxConstraints(minWidth: bw ?? m.b, minHeight: m.b),
            child: Padding(
              padding: EdgeInsets.symmetric(horizontal: full ? 10 : 4),
              child: Row(mainAxisSize: MainAxisSize.min, mainAxisAlignment: MainAxisAlignment.center, children: [
                const _Live(),
                if (full) ...[
                  const SizedBox(width: 8),
                  ConstrainedBox(
                    constraints: const BoxConstraints(maxWidth: 172),
                    child: Column(mainAxisSize: MainAxisSize.min, crossAxisAlignment: CrossAxisAlignment.start, children: [
                      Text(w.title, maxLines: 1, overflow: TextOverflow.ellipsis, style: T.meta.copyWith(fontSize: m.small, color: Colors.white)),
                      if (w.quality.isNotEmpty)
                        Text(w.quality, maxLines: 1, overflow: TextOverflow.ellipsis, style: T.meta.copyWith(fontSize: m.small - 2, color: Colors.white.withValues(alpha: 0.7))),
                    ]),
                  ),
                ],
              ]),
            ),
          ),
        ),
      ),
    );
    return [
      _handle(m, vertical ? sideW : m.b),
      live,
      mode,
      _Btn(key: const Key('dock-input'), m: m, stacked: stacked, width: bw, icon: Icons.keyboard_rounded, label: lab('Ввод', 2), tip: 'Ввод: клавиши, сочетания, текст', selected: w.menu != null && !infoOpen, onTap: () => w.onMenu(w.menu == null || infoOpen ? CtlMenu.input : null)),
      _Btn(key: const Key('dock-slides'), m: m, stacked: stacked, width: bw, icon: Icons.slideshow_rounded, label: lab('Слайды', 2), tip: 'Пульт для слайдов', onTap: () => w.onSlides(true)),
      _Btn(key: const Key('dock-collapse'), m: m, stacked: stacked, width: bw, icon: collapseIcon, tip: 'Свернуть панель', onTap: () => w.onCollapsed(true)),
    ];
  }

  /// Помещаются ли у бокового края все кнопки одной колонкой.
  bool _tallSide(DockMetrics m, double h) => 20 + 7 * m.b + 6 * DockMetrics.gap + 8 <= h;

  double _sideW(DockMetrics m) => math.max(m.b, math.max(_textW('Касание', m.small), _textW('Слайды', m.small)) + 16) + 8;

  /// Высота нижней панели: в одну строку или (узкий экран) в две.
  int _rows(DockMetrics m, double availW) => _level(m, availW) == 4 ? 2 : 1;

  Widget _bar(DockMetrics m, BoxConstraints room) {
    const g = DockMetrics.gap;
    final sideW = _sideW(m);
    Widget body;
    if (widget.edge == DockEdge.bottom) {
      final level = _level(m, room.maxWidth);
      body = Wrap(
        spacing: g,
        runSpacing: g,
        alignment: WrapAlignment.center,
        crossAxisAlignment: WrapCrossAlignment.center,
        children: _items(m, false, math.min(level, 3), sideW),
      );
    } else if (_tallSide(m, room.maxHeight)) {
      final items = _items(m, true, 0, sideW);
      body = Column(mainAxisSize: MainAxisSize.min, children: [for (var i = 0; i < items.length; i++) ...[if (i > 0) const SizedBox(height: g), items[i]]]);
    } else {
      // невысокий экран: у бокового края кнопки в две колонки, иначе нижние не поместятся
      final it = _items(m, true, 0, sideW, grid: true); // ручка, сведения, режимы, ввод, слайды, свернуть
      Widget row(List<Widget> l) => Row(mainAxisSize: MainAxisSize.min, children: [l[0], const SizedBox(width: g), l[1]]);
      body = Column(mainAxisSize: MainAxisSize.min, children: [
        row([it[0], it[1]]),
        const SizedBox(height: g),
        it[2],
        const SizedBox(height: g),
        row([it[3], it[4]]),
        const SizedBox(height: g),
        it[5],
      ]);
    }
    return Container(
      key: const Key('dock-bar'),
      constraints: BoxConstraints(maxWidth: room.maxWidth),
      padding: const EdgeInsets.all(10),
      decoration: _panelBox(Radii.lg + 4),
      child: body,
    );
  }

  // ---------- меню «Ввод» ----------

  Widget _menu(DockMetrics m, double maxW, double maxH) {
    final w = widget;
    final side = w.edge != DockEdge.bottom;
    Widget body;
    if (w.menu == CtlMenu.info) {
      final wd = math.min(math.max(360.0, m.b * 5.5), maxW - 20);
      body = SizedBox(
        width: wd,
        child: Column(mainAxisSize: MainAxisSize.min, crossAxisAlignment: CrossAxisAlignment.start, children: [
          Row(children: [
            const _Live(),
            const SizedBox(width: 10),
            Expanded(child: Text(w.title, maxLines: 2, overflow: TextOverflow.ellipsis, style: T.button.copyWith(fontSize: m.font, color: Colors.white))),
          ]),
          const SizedBox(height: 6),
          Text(
            w.quality.isEmpty ? 'Качество картинки: определяется' : 'Качество картинки: ${w.quality}',
            key: const Key('info-quality'),
            style: T.small.copyWith(fontSize: m.small, color: Colors.white.withValues(alpha: 0.8)),
          ),
          const SizedBox(height: 12),
          if (w.onChangeHost != null)
            _Btn(key: const Key('info-change'), m: m, width: wd, icon: Icons.swap_horiz_rounded, label: 'Сменить компьютер', onTap: w.onChangeHost!),
        ]),
      );
    } else if (w.menu == CtlMenu.input) {
      final bw = math.max(m.b * 3.4, _textW('Сочетания клавиш', m.font) + m.icon + 8 + 40); // самая длинная подпись целиком
      Widget big(CtlMenu to, IconData icon, Key key) =>
          _Btn(key: key, m: m, width: math.min(bw, maxW - 20), height: m.b * 1.3, icon: icon, label: _menuTitles[to], onTap: () => w.onMenu(to));
      final list = [
        big(CtlMenu.keys, Icons.keyboard_alt_outlined, const Key('menu-keys')),
        big(CtlMenu.combos, Icons.keyboard_command_key_rounded, const Key('menu-combos')),
        big(CtlMenu.text, Icons.text_fields_rounded, const Key('menu-text')),
      ];
      body = side
          ? Column(mainAxisSize: MainAxisSize.min, children: [for (var i = 0; i < 3; i++) ...[if (i > 0) const SizedBox(height: DockMetrics.gap), list[i]]])
          : Wrap(spacing: DockMetrics.gap, runSpacing: DockMetrics.gap, alignment: WrapAlignment.center, children: list);
    } else {
      final content = switch (w.menu!) {
        CtlMenu.keys => Wrap(spacing: DockMetrics.gap, runSpacing: DockMetrics.gap, children: [
            for (final (label, icon, vk) in const [
              ('Esc', null, 'ESC'),
              ('Enter', null, 'ENTER'),
              ('Tab', null, 'TAB'),
              (null, Icons.backspace_outlined, 'BACK'),
              (null, Icons.arrow_back_rounded, 'LEFT'),
              (null, Icons.arrow_upward_rounded, 'UP'),
              (null, Icons.arrow_downward_rounded, 'DOWN'),
              (null, Icons.arrow_forward_rounded, 'RIGHT'),
            ])
              _Btn(m: m, label: label, icon: icon, tip: label ?? vk, onTap: () => w.onKey(vk)),
          ]),
        CtlMenu.combos => Wrap(spacing: DockMetrics.gap, runSpacing: DockMetrics.gap, children: [
            for (final c in const [['CTRL', 'C'], ['CTRL', 'V'], ['CTRL', 'Z'], ['CTRL', 'S'], ['ALT', 'TAB']])
              _Btn(m: m, label: c.map((k) => k[0] + k.substring(1).toLowerCase()).join('+'), onTap: () => w.onCombo(c)),
            _Btn(m: m, label: 'F5', onTap: () => w.onKey('F5')),
          ]),
        CtlMenu.text => SizedBox(width: math.min(640, maxW - 20), child: _TextEntry(m: m, onText: w.onText, onEnter: () => w.onKey('ENTER'))),
        CtlMenu.input || CtlMenu.info => const SizedBox(),
      };
      body = Column(
        mainAxisSize: MainAxisSize.min,
        crossAxisAlignment: CrossAxisAlignment.start,
        children: [
          Row(mainAxisSize: MainAxisSize.min, children: [
            _Btn(key: const Key('menu-back'), m: m, icon: Icons.arrow_back_rounded, tip: 'Назад к меню «Ввод»', onTap: () => w.onMenu(CtlMenu.input)),
            const SizedBox(width: 12),
            Flexible(child: Text(_menuTitles[w.menu!]!, maxLines: 1, overflow: TextOverflow.ellipsis, style: T.button.copyWith(fontSize: m.font, color: Colors.white))),
          ]),
          const SizedBox(height: DockMetrics.gap),
          content,
        ],
      );
    }
    return Container(
      key: const Key('dock-menu'),
      constraints: BoxConstraints(maxWidth: maxW, maxHeight: maxH),
      padding: const EdgeInsets.all(10),
      decoration: _panelBox(),
      child: SingleChildScrollView(child: body),
    );
  }

  // ---------- пульт слайдов ----------

  Widget _remote(DockMetrics m, double avail) {
    final w = widget;
    final wide = m.b * 2.3 * 2 + m.b * 3.6 + DockMetrics.gap + 34 + 20 <= avail;
    final side = wide ? m.b * 2.3 : m.b;
    final nextW = math.max(m.b * 2, math.min(m.b * 3.6, avail - 20 - 2 * side - DockMetrics.gap - 34)); // «Дальше» всегда шире соседей
    return Container(
      key: const Key('slides-remote'),
      padding: const EdgeInsets.all(10),
      decoration: _panelBox(Radii.lg + 4),
      child: Row(mainAxisSize: MainAxisSize.min, children: [
        _Btn(key: const Key('slide-prev'), m: m, width: side, icon: Icons.arrow_back_rounded, label: wide ? 'Назад' : null, tip: 'Предыдущий слайд', onTap: () => w.onKey('LEFT')),
        const SizedBox(width: DockMetrics.gap),
        _Btn(key: const Key('slide-next'), m: m, width: nextW, icon: Icons.arrow_forward_rounded, iconAfter: true, label: 'Дальше', tip: 'Следующий слайд', selected: true, onTap: () => w.onKey('RIGHT')),
        const SizedBox(width: 16),
        Container(width: 2, height: m.b * 0.6, color: Colors.white.withValues(alpha: 0.25)),
        const SizedBox(width: 16),
        _Btn(key: const Key('slide-exit'), m: m, width: side, icon: Icons.close_rounded, label: wide ? 'Выйти' : null, tip: 'Выйти из пульта', onTap: () => w.onSlides(false)),
      ]),
    );
  }

  // ---------- язычок свёрнутой панели ----------

  Widget _tab(DockMetrics m) {
    final e = widget.edge;
    final r = Radius.circular(Radii.lg);
    final radius = switch (e) {
      DockEdge.bottom => BorderRadius.vertical(top: r),
      DockEdge.left => BorderRadius.horizontal(right: r),
      DockEdge.right => BorderRadius.horizontal(left: r),
    };
    final icon = switch (e) {
      DockEdge.bottom => Icons.keyboard_arrow_up_rounded,
      DockEdge.left => Icons.chevron_right_rounded,
      DockEdge.right => Icons.chevron_left_rounded,
    };
    final arrow = Icon(icon, size: m.icon * 1.1, color: C.primary);
    final shape = RoundedRectangleBorder(borderRadius: radius, side: const BorderSide(color: C.primary, width: 2));
    return Semantics(
      button: true,
      label: 'Открыть панель управления',
      excludeSemantics: true,
      child: Material(
        key: const Key('dock-tab'),
        color: C.ink.withValues(alpha: 0.92),
        shape: shape,
        child: InkWell(
          customBorder: shape,
          onTap: () => widget.onCollapsed(false),
          child: e == DockEdge.bottom
              ? SizedBox(
                  height: m.b,
                  child: Padding(
                    padding: const EdgeInsets.symmetric(horizontal: 20),
                    child: Row(mainAxisSize: MainAxisSize.min, children: [
                      const _Live(),
                      const SizedBox(width: 10),
                      Text('Управление', style: T.button.copyWith(fontSize: m.small, color: Colors.white)),
                      const SizedBox(width: 6),
                      arrow,
                    ]),
                  ),
                )
              : SizedBox(
                  width: m.b,
                  height: m.b * 2.4,
                  child: Column(mainAxisAlignment: MainAxisAlignment.center, children: [arrow, const SizedBox(height: 10), const _Live()]),
                ),
        ),
      ),
    );
  }

  @override
  Widget build(BuildContext context) => _Unscaled(child: Builder(builder: _build));

  Widget _build(BuildContext context) {
    final mq = MediaQuery.of(context);
    final m = DockMetrics(mq.size);
    final w = widget;
    return LayoutBuilder(builder: (context, c) {
      _area = c.biggest;
      final pad = mq.padding;
      final kb = mq.viewInsets.bottom; // экранная клавиатура: панель с полем текста поднимается над ней
      final availW = c.maxWidth - pad.horizontal - 24;
      final availH = c.maxHeight - pad.vertical - kb - 24;
      final children = <Widget>[];

      if (w.slides) {
        children.add(Positioned(left: 0, right: 0, bottom: pad.bottom + 12, child: Center(child: _remote(m, availW))));
      } else if (w.collapsed) {
        children.add(switch (w.edge) {
          DockEdge.bottom => Positioned(left: 0, right: 0, bottom: pad.bottom, child: Center(child: _tab(m))),
          DockEdge.left => Positioned(left: pad.left, top: 0, bottom: 0, child: Center(child: _tab(m))),
          DockEdge.right => Positioned(right: pad.right, top: 0, bottom: 0, child: Center(child: _tab(m))),
        });
      } else {
        if (w.menu != null) {
          // касание мимо меню только закрывает его: до ПК оно не доходит
          children.add(Positioned.fill(child: Listener(key: const Key('menu-barrier'), behavior: HitTestBehavior.opaque, onPointerDown: (_) => w.onMenu(null))));
        }
        final bottom = w.edge == DockEdge.bottom;
        final bar = _bar(m, BoxConstraints(maxWidth: availW, maxHeight: availH));
        final barH = _rows(m, availW) * (m.b + 8) + 28;
        Widget group;
        if (bottom) {
          group = Column(mainAxisSize: MainAxisSize.min, children: [
            if (w.menu != null) ...[_menu(m, math.min(900, availW), availH - barH - DockMetrics.gap), const SizedBox(height: DockMetrics.gap)],
            bar,
          ]);
        } else {
          final sideW = _sideW(m) * (_tallSide(m, availH) ? 1 : 2) + 28;
          final menu = w.menu == null ? null : _menu(m, math.min(620, availW - sideW - DockMetrics.gap), availH);
          group = Row(mainAxisSize: MainAxisSize.min, children: [
            if (w.edge == DockEdge.right && menu != null) ...[menu, const SizedBox(width: DockMetrics.gap)],
            bar,
            if (w.edge == DockEdge.left && menu != null) ...[const SizedBox(width: DockMetrics.gap), menu],
          ]);
        }
        // обёртка есть всегда: если она появится только на время перетаскивания, ручка пересоздастся и жест оборвётся
        final dragging = _start != null && _finger != null;
        group = Transform.translate(offset: dragging ? _finger! - _start! : Offset.zero, child: Opacity(opacity: dragging ? 0.85 : 1, child: group));
        children.add(Positioned.fill(
          child: Padding(
            padding: EdgeInsets.fromLTRB(pad.left + 12, pad.top + 12, pad.right + 12, pad.bottom + kb + 12),
            child: Align(
              alignment: switch (w.edge) { DockEdge.bottom => Alignment.bottomCenter, DockEdge.left => Alignment.centerLeft, DockEdge.right => Alignment.centerRight },
              child: group,
            ),
          ),
        ));
        if (_finger != null) children.add(_hint(_nearest(_finger!), c.biggest));
      }
      return Stack(children: children);
    });
  }

  /// Пока панель тащат: оранжевая полоса у края, к которому она встанет.
  Widget _hint(DockEdge e, Size s) => IgnorePointer(
        child: switch (e) {
          DockEdge.bottom => Align(alignment: Alignment.bottomCenter, child: _strip(s.width * 0.4, 6)),
          DockEdge.left => Align(alignment: Alignment.centerLeft, child: _strip(6, s.height * 0.4)),
          DockEdge.right => Align(alignment: Alignment.centerRight, child: _strip(6, s.height * 0.4)),
        },
      );

  Widget _strip(double w, double h) => Container(width: w, height: h, decoration: BoxDecoration(color: C.primary.withValues(alpha: 0.85), borderRadius: BorderRadius.circular(3)));
}

/// adaptiveScale (ui.dart) увеличивает весь интерфейс большого экрана в k раз (до 3). Панели поверх трансляции это
/// не нужно: её кнопки и так рассчитаны на палец, а увеличенные в k раз они на доске вырастали до ладони и закрывали
/// картинку. Здесь увеличение снимается: внутри - настоящие точки экрана.
class _Unscaled extends StatelessWidget {
  const _Unscaled({required this.child});
  final Widget child;
  @override
  Widget build(BuildContext context) {
    final mq = MediaQuery.of(context);
    final k = mq.devicePixelRatio / View.of(context).devicePixelRatio;
    if (k < 1.01) return child;
    return LayoutBuilder(builder: (context, c) {
      final size = c.biggest * k;
      return OverflowBox(
        alignment: Alignment.topLeft,
        minWidth: size.width,
        maxWidth: size.width,
        minHeight: size.height,
        maxHeight: size.height,
        child: Transform.scale(
          scale: 1 / k,
          alignment: Alignment.topLeft,
          child: MediaQuery(
            data: mq.copyWith(
              size: mq.size * k,
              devicePixelRatio: mq.devicePixelRatio / k,
              padding: mq.padding * k,
              viewPadding: mq.viewPadding * k,
              viewInsets: mq.viewInsets * k,
            ),
            child: child,
          ),
        ),
      );
    });
  }
}

/// Поле набора: системная клавиатура -> разница с прежним текстом уходит на ПК. Enter отправляет клавишу и очищает поле.
class _TextEntry extends StatefulWidget {
  const _TextEntry({required this.m, required this.onText, required this.onEnter});
  final DockMetrics m;
  final void Function(String prev, String next) onText;
  final VoidCallback onEnter;
  @override
  State<_TextEntry> createState() => _TextEntryState();
}

class _TextEntryState extends State<_TextEntry> {
  final c = TextEditingController();
  final focus = FocusNode();
  String prev = '';

  @override
  void dispose() {
    c.dispose();
    focus.dispose();
    super.dispose();
  }

  void _changed(String v) {
    widget.onText(prev, v);
    prev = v;
    if (v.length > 200) _clear(); // поле - не документ: набранное уже на ПК
  }

  void _clear() {
    c.clear();
    prev = '';
  }

  void _enter() {
    widget.onEnter();
    _clear();
    focus.requestFocus(); // клавиатура остаётся: можно набирать дальше
  }

  @override
  Widget build(BuildContext context) => Row(
        children: [
          Expanded(
            child: SizedBox(
              height: widget.m.b,
              child: TextField(
                controller: c,
                focusNode: focus,
                autofocus: true,
                autocorrect: false,
                enableSuggestions: false,
                maxLines: 1,
                textInputAction: TextInputAction.send,
                style: T.body.copyWith(color: Colors.white, fontSize: widget.m.font),
                cursorColor: C.primary,
                onChanged: _changed,
                onEditingComplete: _enter,
                decoration: InputDecoration(
                  hintText: 'Печатайте здесь: текст появится на компьютере',
                  hintStyle: T.body.copyWith(color: Colors.white.withValues(alpha: 0.5), fontSize: widget.m.small),
                  filled: true,
                  fillColor: Colors.white.withValues(alpha: 0.1),
                  contentPadding: const EdgeInsets.symmetric(horizontal: 16),
                  border: OutlineInputBorder(borderRadius: BorderRadius.circular(Radii.md), borderSide: BorderSide.none),
                  focusedBorder: OutlineInputBorder(borderRadius: BorderRadius.circular(Radii.md), borderSide: const BorderSide(color: C.primary, width: 2)),
                ),
              ),
            ),
          ),
          const SizedBox(width: DockMetrics.gap),
          _Btn(m: widget.m, icon: Icons.keyboard_return_rounded, tip: 'Enter', onTap: _enter),
        ],
      );
}

/// Короткое сообщение вверху экрана (внизу - панель управления): почему управление не началось или остановилось.
class ToastPill extends StatelessWidget {
  const ToastPill({super.key, required this.text});
  final String text;
  @override
  Widget build(BuildContext context) => SafeArea(
        child: Align(
          alignment: Alignment.topCenter,
          child: Semantics(
            liveRegion: true,
            child: Container(
              margin: const EdgeInsets.all(20),
              constraints: const BoxConstraints(maxWidth: 560),
              padding: const EdgeInsets.symmetric(horizontal: 18, vertical: 14),
              decoration: BoxDecoration(color: C.ink.withValues(alpha: 0.94), borderRadius: BorderRadius.circular(Radii.lg)),
              child: Text(text, style: T.small.copyWith(color: Colors.white, fontSize: 15), textAlign: TextAlign.center),
            ),
          ),
        ),
      );
}
