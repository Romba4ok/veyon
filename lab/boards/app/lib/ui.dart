// Интерфейс CaspianScreen на доске: дизайн-токены, компоненты и экраны. Только вид: сеть, плеер и состояние - в main.dart.
// Вид - как у окна программы на ПК (pc/ui): белые карточки, мягкие тени, фирменный оранжевый, шрифт Inter.
import 'dart:math' as math;

import 'package:flutter/material.dart';
import 'package:flutter/services.dart';

// ---------- токены ----------

abstract final class C {
  static const primary = Color(0xFFFF7900); // бренд: логотип, рамки выбора, индикаторы - не под текст
  static const primaryPressed = Color(0xFFE86B00);
  static const primaryLight = Color(0xFFFFF0E3);
  static const primarySurface = Color(0xFFFFF7F0);
  // заливка кнопок: белый текст на ней 4.6:1 (норма для любого размера); у #FF7900 всего 2.6
  static const action = Color(0xFFC55000);
  static const actionPressed = Color(0xFFA63F00);
  static const orangeText = Color(0xFFB54700); // оранжевый текст: 5.4 на белом, 4.9 на светло-оранжевом
  static const bg = Color(0xFFFFFFFF);
  static const bg2 = Color(0xFFF7F8FA);
  static const card = Color(0xFFFFFFFF);
  static const text = Color(0xFF242424);
  static const text2 = Color(0xFF707070); // 4.7 на bg2 и primarySurface
  static const border = Color(0xFFE8E8E8);
  static const success = Color(0xFF22B573);
  static const successBg = Color(0xFFE8F8F0);
  static const successText = Color(0xFF13804F); // у #22B573 на белом только 2.7
  static const error = Color(0xFFE54848);
  static const warning = Color(0xFFF0A52B);
  static const ink = Color(0xFF1C1D21); // рамки мониторов на иллюстрациях, панель поверх трансляции
}

abstract final class Radii {
  static const sm = 8.0, md = 12.0, lg = 16.0, xl = 24.0;
}

abstract final class Motion {
  static const fast = Duration(milliseconds: 150), base = Duration(milliseconds: 200), slow = Duration(milliseconds: 250);
  static const curve = Curves.easeOutCubic;
}

const shadowCard = [
  BoxShadow(color: Color(0x0A1A1F36), blurRadius: 16, offset: Offset(0, 4)),
  BoxShadow(color: Color(0x081A1F36), blurRadius: 2, offset: Offset(0, 1)),
];

abstract final class T {
  static const _f = 'Inter';
  static const display = TextStyle(
    fontFamily: _f,
    fontSize: 40,
    height: 1.15,
    fontWeight: FontWeight.w600,
    color: C.text,
    letterSpacing: -0.6,
  );
  static const h1 = TextStyle(
    fontFamily: _f,
    fontSize: 28,
    height: 1.2,
    fontWeight: FontWeight.w600,
    color: C.text,
    letterSpacing: -0.3,
  );
  static const h2 = TextStyle(fontFamily: _f, fontSize: 20, height: 1.3, fontWeight: FontWeight.w600, color: C.text);
  static const h3 = TextStyle(fontFamily: _f, fontSize: 17, height: 1.3, fontWeight: FontWeight.w600, color: C.text);
  static const lead = TextStyle(fontFamily: _f, fontSize: 18, height: 1.45, color: C.text2);
  static const body = TextStyle(fontFamily: _f, fontSize: 16, height: 1.45, color: C.text);
  static const small = TextStyle(fontFamily: _f, fontSize: 14, height: 1.4, color: C.text2);
  static const meta = TextStyle(fontFamily: _f, fontSize: 13, height: 1.3, fontWeight: FontWeight.w500, color: C.text2);
  static const button = TextStyle(fontFamily: _f, fontSize: 17, height: 1.2, fontWeight: FontWeight.w600);
}

ThemeData caspianTheme() => ThemeData(
  useMaterial3: true,
  fontFamily: 'Inter',
  scaffoldBackgroundColor: C.bg,
  colorScheme: ColorScheme.fromSeed(
    seedColor: C.primary,
  ).copyWith(primary: C.action, onPrimary: Colors.white, surface: C.bg, onSurface: C.text, error: C.error),
  textSelectionTheme: const TextSelectionThemeData(cursorColor: C.primary, selectionHandleColor: C.primary),
  dialogTheme: const DialogThemeData(backgroundColor: C.bg, surfaceTintColor: Colors.transparent),
);

// ---------- адаптивность ----------

enum Layout { compact, landscape, wide }

/// compact - телефон вертикально, landscape - телефон горизонтально, wide - планшет и доска.
Layout layoutOf(Size s) => s.width < 600 ? Layout.compact : (s.height < 500 ? Layout.landscape : Layout.wide);

/// Доска и планшет: вёрстка рассчитана на холст около 1280×760; экран больше - рисуем на холсте и увеличиваем целиком,
/// вместе с текстом, касаниями и диалогами. Телефонную вёрстку не растягиваем, вёрстку доски не сжимаем.
Widget adaptiveScale(BuildContext context, Widget? child) {
  final mq = MediaQuery.of(context);
  final s = mq.size;
  final wide = s.shortestSide >= 600 || (s.width >= 900 && s.height >= 500);
  final k = wide ? math.min(s.width / 1280, s.height / 760).clamp(1.0, 3.0) : 1.0;
  if (k == 1.0 || child == null) return child ?? const SizedBox();
  return FittedBox(
    fit: BoxFit.fill,
    alignment: Alignment.topLeft,
    child: SizedBox(
      width: s.width / k,
      height: s.height / k,
      child: MediaQuery(
        data: mq.copyWith(
          size: s / k,
          devicePixelRatio: mq.devicePixelRatio * k,
          padding: mq.padding / k,
          viewPadding: mq.viewPadding / k,
          viewInsets: mq.viewInsets / k, // экранная клавиатура
        ),
        child: child,
      ),
    ),
  );
}

// ---------- данные ----------

/// Имя ПК -> (номер кабинета, остальное): 'teacher-605' -> ('605', 'teacher'); без цифр - (null, имя).
(String?, String) plate(String name) {
  // номер - только отдельное число: в 'DESKTOP-4K2J' или 'POCO M4' цифры - часть имени, а не кабинет
  // из нескольких - последнее: номер кабинета пишут в конце ('Maxon AR-65 605')
  final m = RegExp(r'(?<![\p{L}\p{N}])\d+(?![\p{L}\p{N}])', unicode: true).allMatches(name).lastOrNull;
  if (m == null) return (null, name);
  final before = name.substring(0, m.start).replaceFirst(RegExp(r'[\s\-_№#]+$'), '');
  final after = name.substring(m.end).replaceFirst(RegExp(r'^[\s\-_]+'), '');
  return (m.group(0), '$before $after'.trim());
}

/// Заголовок карточки: «Кабинет 605», если в имени ПК есть номер, иначе само имя.
String roomTitle(String name) {
  final (n, _) = plate(name);
  return n == null ? name : 'Кабинет $n';
}

/// Адрес из поля ручного ввода -> 'ip:порт' или null. Принимает и полный адрес потока: http://ip:порт/stream.
String? parseAddress(String v) {
  final s = v.trim().replaceFirst(RegExp(r'^\w+://'), '').split('/').first;
  final m = RegExp(r'^(\d{1,3})\.(\d{1,3})\.(\d{1,3})\.(\d{1,3})(?::(\d{1,5}))?$').firstMatch(s);
  if (m == null) return null;
  for (var i = 1; i <= 4; i++) {
    if (int.parse(m.group(i)!) > 255) return null;
  }
  final port = int.parse(m.group(5) ?? '8765');
  if (port < 1 || port > 65535) return null;
  return '${m.group(1)}.${m.group(2)}.${m.group(3)}.${m.group(4)}:$port';
}

// ---------- базовые компоненты ----------

class CaspianLogo extends StatelessWidget {
  const CaspianLogo({super.key, this.size = 36});
  final double size;
  @override
  Widget build(BuildContext context) => SizedBox.square(
    dimension: size,
    child: Image.asset('assets/logo.png', filterQuality: FilterQuality.medium),
  );
}

class AppHeader extends StatelessWidget {
  const AppHeader({super.key, this.trailing = const [], this.compact = false});
  final List<Widget> trailing;
  final bool compact;
  @override
  Widget build(BuildContext context) => Padding(
    padding: compact ? const EdgeInsets.fromLTRB(20, 14, 16, 10) : const EdgeInsets.fromLTRB(40, 24, 40, 8),
    child: Row(
      children: [
        CaspianLogo(size: compact ? 32 : 40),
        SizedBox(width: compact ? 10 : 14),
        Expanded(
          child: Text(
            'CaspianScreen',
            style: (compact ? T.h3 : T.h2).copyWith(letterSpacing: -0.2),
            maxLines: 1,
            overflow: TextOverflow.ellipsis,
          ),
        ),
        for (final (i, w) in trailing.indexed) ...[if (i > 0) const SizedBox(width: 12), w],
      ],
    ),
  );
}

class PrimaryButton extends StatelessWidget {
  const PrimaryButton({super.key, required this.label, required this.onPressed, this.icon, this.expand = false, this.dense = false});
  final String label;
  final IconData? icon;
  final VoidCallback? onPressed; // null - кнопка неактивна
  final bool expand, dense; // dense - для карточек: 48 dp по высоте, меньше полей
  @override
  Widget build(BuildContext context) => FilledButton(
    onPressed: onPressed,
    style: ButtonStyle(
      minimumSize: WidgetStatePropertyAll(Size(expand ? double.infinity : 0, dense ? 48 : 52)),
      padding: WidgetStatePropertyAll(EdgeInsets.symmetric(horizontal: dense ? 14 : 22)),
      backgroundColor: WidgetStateProperty.resolveWith(
        (s) => s.contains(WidgetState.disabled) ? C.border : (s.contains(WidgetState.pressed) ? C.actionPressed : C.action),
      ),
      foregroundColor: WidgetStateProperty.resolveWith((s) => s.contains(WidgetState.disabled) ? C.text2 : Colors.white),
      overlayColor: const WidgetStatePropertyAll(Color(0x14FFFFFF)),
      textStyle: WidgetStatePropertyAll(dense ? T.button.copyWith(fontSize: 15) : T.button),
      shape: const WidgetStatePropertyAll(RoundedRectangleBorder(borderRadius: BorderRadius.all(Radius.circular(Radii.md)))),
      elevation: const WidgetStatePropertyAll(0),
    ),
    child: _label(icon, label),
  );
}

class SecondaryButton extends StatelessWidget {
  const SecondaryButton({
    super.key,
    required this.label,
    required this.onPressed,
    this.icon,
    this.expand = false,
    this.dense = false,
  });
  final String label;
  final IconData? icon;
  final VoidCallback? onPressed;
  final bool expand, dense; // dense - для шапки телефона: те же 48 dp по высоте, меньше полей
  @override
  Widget build(BuildContext context) => OutlinedButton(
    onPressed: onPressed,
    style: ButtonStyle(
      minimumSize: WidgetStatePropertyAll(Size(expand ? double.infinity : 0, dense ? 48 : 52)),
      padding: WidgetStatePropertyAll(EdgeInsets.symmetric(horizontal: dense ? 14 : 20)),
      backgroundColor: WidgetStateProperty.resolveWith((s) => s.contains(WidgetState.pressed) ? C.primarySurface : C.bg),
      foregroundColor: WidgetStateProperty.resolveWith((s) => s.contains(WidgetState.disabled) ? const Color(0xFF9A9DA3) : C.text),
      iconColor: WidgetStateProperty.resolveWith((s) => s.contains(WidgetState.disabled) ? const Color(0xFF9A9DA3) : C.orangeText),
      overlayColor: const WidgetStatePropertyAll(Color(0x0AFF7900)),
      side: WidgetStateProperty.resolveWith(
        (s) => BorderSide(color: s.contains(WidgetState.pressed) ? C.primary : C.border, width: 1.5),
      ),
      textStyle: WidgetStatePropertyAll(dense ? T.button.copyWith(fontSize: 15) : T.button),
      shape: const WidgetStatePropertyAll(RoundedRectangleBorder(borderRadius: BorderRadius.all(Radius.circular(Radii.md)))),
    ),
    child: _label(icon, label),
  );
}

Widget _label(IconData? icon, String label) => icon == null
    ? Text(label, maxLines: 1, overflow: TextOverflow.ellipsis)
    : Row(
        mainAxisSize: MainAxisSize.min,
        children: [
          Icon(icon, size: 20),
          const SizedBox(width: 10),
          Flexible(child: Text(label, maxLines: 1, overflow: TextOverflow.ellipsis)),
        ],
      );

class _Dot extends StatelessWidget {
  const _Dot(this.color);
  final Color color;
  @override
  Widget build(BuildContext context) => Container(
    width: 8,
    height: 8,
    decoration: BoxDecoration(color: color, shape: BoxShape.circle),
  );
}

/// «Ищем компьютеры»: пульсирующая точка. Анимация живёт, только пока индикатор на экране.
class SearchIndicator extends StatefulWidget {
  const SearchIndicator({super.key, required this.count, this.compact = false});
  final int count;
  final bool compact;
  @override
  State<SearchIndicator> createState() => _SearchIndicatorState();
}

class _SearchIndicatorState extends State<SearchIndicator> with SingleTickerProviderStateMixin {
  late final a = AnimationController(vsync: this, duration: const Duration(milliseconds: 1600))..repeat();
  @override
  void dispose() {
    a.dispose();
    super.dispose();
  }

  @override
  Widget build(BuildContext context) {
    final text = widget.compact
        ? 'Поиск'
        : widget.count == 0
        ? 'Ищем компьютеры'
        : 'Найдено: ${widget.count}';
    return Semantics(
      label: 'Поиск компьютеров идёт',
      child: Container(
        padding: const EdgeInsets.fromLTRB(10, 7, 14, 7),
        decoration: BoxDecoration(
          color: C.bg,
          border: Border.all(color: C.border),
          borderRadius: BorderRadius.circular(99),
        ),
        child: Row(
          mainAxisSize: MainAxisSize.min,
          children: [
            RepaintBoundary(
              child: SizedBox.square(
                dimension: 16,
                child: AnimatedBuilder(
                  animation: a,
                  builder: (_, _) => CustomPaint(painter: _PulsePainter(a.value)),
                ),
              ),
            ),
            const SizedBox(width: 8),
            Text(text, style: T.meta.copyWith(color: C.text)),
          ],
        ),
      ),
    );
  }
}

class _PulsePainter extends CustomPainter {
  _PulsePainter(this.t);
  final double t;
  @override
  void paint(Canvas c, Size s) {
    final o = s.center(Offset.zero);
    c.drawCircle(o, 3 + 5 * t, Paint()..color = C.primary.withValues(alpha: 0.35 * (1 - t)));
    c.drawCircle(o, 4, Paint()..color = C.primary);
  }

  @override
  bool shouldRepaint(_PulsePainter old) => old.t != t;
}

/// IP этого устройства: по нему админ подключает его в окне программы на ПК («Устройства» → «Подключить устройство»).
class DeviceIp extends StatelessWidget {
  const DeviceIp(this.ip, {super.key, this.dark = false});
  final String? ip;
  final bool dark;
  @override
  Widget build(BuildContext context) {
    final c = dark ? Colors.white.withValues(alpha: 0.72) : C.text2;
    return Row(
      mainAxisSize: MainAxisSize.min,
      children: [
        Icon(Icons.lan_outlined, size: 16, color: c),
        const SizedBox(width: 6),
        Flexible(
          child: Text.rich(
            TextSpan(
              children: [
                const TextSpan(text: 'IP этого устройства: '),
                TextSpan(
                  text: ip ?? 'нет сети',
                  style: TextStyle(fontWeight: FontWeight.w600, color: dark ? Colors.white : C.text),
                ),
              ],
            ),
            style: T.meta.copyWith(color: c),
            maxLines: 1,
            overflow: TextOverflow.ellipsis,
          ),
        ),
      ],
    );
  }
}

/// Плавное появление карточки один раз: ключ карточки - адрес ПК, при обновлении списка она не мигает.
class Appear extends StatelessWidget {
  const Appear({super.key, required this.index, required this.child});
  final int index;
  final Widget child;
  @override
  Widget build(BuildContext context) {
    final delay = math.min(index, 6) * 40;
    return TweenAnimationBuilder<double>(
      tween: Tween(begin: 0, end: 1),
      duration: Duration(milliseconds: 220 + delay),
      curve: Interval(delay / (220 + delay), 1, curve: Motion.curve),
      builder: (_, v, ch) => Opacity(
        opacity: v,
        child: Transform.translate(offset: Offset(0, 12 * (1 - v)), child: ch),
      ),
      child: child,
    );
  }
}

// ---------- иллюстрации (вектор, без файлов) ----------

/// Монитор с фирменной заставкой. Это рисунок, а не снимок экрана ПК.
class MonitorArt extends StatelessWidget {
  const MonitorArt({super.key, this.dim = false});
  final bool dim;
  @override
  Widget build(BuildContext context) => AspectRatio(aspectRatio: 1.45, child: CustomPaint(painter: _MonitorPainter(dim)));
}

class _MonitorPainter extends CustomPainter {
  _MonitorPainter(this.dim);
  final bool dim;
  @override
  void paint(Canvas c, Size s) => paintMonitor(c, Offset.zero & s, dim: dim);
  @override
  bool shouldRepaint(_MonitorPainter old) => old.dim != dim;
}

/// Монитор в прямоугольнике r (пропорции примерно 1.45:1): рамка, экран с заставкой, подставка.
void paintMonitor(Canvas c, Rect r, {bool dim = false}) {
  final w = r.width, h = r.height;
  final body = Rect.fromLTWH(r.left, r.top, w, h * 0.76);
  final rad = Radius.circular(w * 0.045);
  // ножка и основание
  final neck = Rect.fromCenter(center: Offset(r.center.dx, r.top + h * 0.83), width: w * 0.1, height: h * 0.16);
  c.drawRect(neck, Paint()..color = const Color(0xFFD9DCE1));
  c.drawRRect(
    RRect.fromRectAndRadius(
      Rect.fromCenter(center: Offset(r.center.dx, r.bottom - h * 0.03), width: w * 0.36, height: h * 0.06),
      Radius.circular(h * 0.03),
    ),
    Paint()..color = const Color(0xFFC9CDD3),
  );
  c.drawRRect(
    RRect.fromRectAndRadius(body.shift(Offset(0, h * 0.02)), rad),
    Paint()
      ..color = const Color(0x22000000)
      ..maskFilter = MaskFilter.blur(BlurStyle.normal, w * 0.02),
  );
  c.drawRRect(RRect.fromRectAndRadius(body, rad), Paint()..color = C.ink);
  final scr = body.deflate(w * 0.03);
  paintScreen(c, scr, Radius.circular(w * 0.02), dim: dim);
}

/// Фирменная заставка: оранжевый градиент с мягкими волнами, как на макетах CaspianAdmin.
void paintScreen(Canvas c, Rect scr, Radius rad, {bool dim = false, bool light = false}) {
  c.save();
  c.clipRRect(RRect.fromRectAndRadius(scr, rad));
  final colors = dim
      ? const [Color(0xFFE4E6EA), Color(0xFFC9CDD3)]
      : light
      ? const [Color(0xFFFFFFFF), C.primaryLight]
      : const [Color(0xFFFFA24D), C.primary, Color(0xFFB34700)];
  c.drawRect(
    scr,
    Paint()..shader = LinearGradient(begin: Alignment.topLeft, end: Alignment.bottomRight, colors: colors).createShader(scr),
  );
  final w = scr.width, h = scr.height, o = scr.topLeft;
  final wave = Path()
    ..moveTo(o.dx - w * 0.1, o.dy + h * 1.05)
    ..cubicTo(o.dx + w * 0.25, o.dy + h * 0.35, o.dx + w * 0.55, o.dy + h * 1.0, o.dx + w * 1.1, o.dy + h * 0.15)
    ..lineTo(o.dx + w * 1.1, o.dy + h * 1.1)
    ..close();
  c.drawPath(
    wave,
    Paint()
      ..color =
          (dim
                  ? Colors.white
                  : light
                  ? C.primary
                  : const Color(0xFF2A1406))
              .withValues(alpha: light ? 0.10 : 0.22),
  );
  final glow = Path()
    ..moveTo(o.dx - w * 0.1, o.dy + h * 0.55)
    ..cubicTo(o.dx + w * 0.3, o.dy + h * 0.05, o.dx + w * 0.6, o.dy + h * 0.6, o.dx + w * 1.1, o.dy - h * 0.05)
    ..lineTo(o.dx + w * 1.1, o.dy + h * 0.12)
    ..cubicTo(o.dx + w * 0.6, o.dy + h * 0.75, o.dx + w * 0.3, o.dy + h * 0.2, o.dx - w * 0.1, o.dy + h * 0.72)
    ..close();
  c.drawPath(
    glow,
    Paint()
      ..color = Colors.white.withValues(
        alpha: dim
            ? 0.35
            : light
            ? 0.6
            : 0.22,
      ),
  );
  c.restore();
}

/// Компьютер учителя и доска, между ними беспроводная связь. [t] 0..1 - бегущие точки (null - статичная картинка).
class LinkArt extends StatelessWidget {
  const LinkArt({super.key, this.animate = false});
  final bool animate;
  @override
  Widget build(BuildContext context) =>
      AspectRatio(aspectRatio: 2.3, child: animate ? const _AnimatedLink() : CustomPaint(painter: _LinkPainter(null)));
}

class _AnimatedLink extends StatefulWidget {
  const _AnimatedLink();
  @override
  State<_AnimatedLink> createState() => _AnimatedLinkState();
}

class _AnimatedLinkState extends State<_AnimatedLink> with SingleTickerProviderStateMixin {
  late final a = AnimationController(vsync: this, duration: const Duration(milliseconds: 1400))..repeat();
  @override
  void dispose() {
    a.dispose();
    super.dispose();
  }

  @override
  Widget build(BuildContext context) => RepaintBoundary(
    child: AnimatedBuilder(
      animation: a,
      builder: (_, _) => CustomPaint(painter: _LinkPainter(a.value)),
    ),
  );
}

class _LinkPainter extends CustomPainter {
  _LinkPainter(this.t);
  final double? t;
  @override
  void paint(Canvas c, Size s) {
    final w = s.width, h = s.height;
    // подложка - мягкое пятно, чтобы рисунок не висел в пустоте
    c.drawOval(
      Rect.fromCenter(center: Offset(w * 0.5, h * 0.92), width: w * 0.9, height: h * 0.1),
      Paint()..color = const Color(0xFFEFF1F4),
    );
    // компьютер учителя слева
    paintMonitor(c, Rect.fromLTWH(w * 0.04, h * 0.3, w * 0.27, w * 0.27 / 1.45));
    // доска справа: широкий экран на стойке
    final board = Rect.fromLTWH(w * 0.58, h * 0.08, w * 0.4, w * 0.4 / 1.78);
    final legX = [board.left + board.width * 0.18, board.right - board.width * 0.18];
    for (final x in legX) {
      c.drawRect(
        Rect.fromLTWH(x - w * 0.006, board.bottom, w * 0.012, h * 0.9 - board.bottom),
        Paint()..color = const Color(0xFFC9CDD3),
      );
    }
    final br = Radius.circular(w * 0.014);
    c.drawRRect(RRect.fromRectAndRadius(board, br), Paint()..color = C.ink);
    paintScreen(c, board.deflate(w * 0.008), br, light: t != null);
    // связь: дуга из точек от компьютера к доске
    final a = Offset(w * 0.33, h * 0.42), b = Offset(w * 0.565, h * 0.34);
    final ctrl = Offset(w * 0.45, h * 0.12);
    Offset at(double u) => Offset(
      (1 - u) * (1 - u) * a.dx + 2 * (1 - u) * u * ctrl.dx + u * u * b.dx,
      (1 - u) * (1 - u) * a.dy + 2 * (1 - u) * u * ctrl.dy + u * u * b.dy,
    );
    const n = 9;
    for (var i = 0; i < n; i++) {
      final u = i / (n - 1);
      var alpha = 0.35, r = w * 0.0045;
      if (t != null) {
        final d = ((u - t!) % 1 + 1) % 1; // расстояние за «головой» волны
        final k = math.max(0.0, 1 - d * 3.2);
        alpha = 0.25 + 0.75 * k;
        r = w * (0.0045 + 0.003 * k);
      }
      c.drawCircle(at(u), r, Paint()..color = C.primary.withValues(alpha: alpha));
    }
    // значок беспроводной передачи над дугой
    final top = at(0.5) - Offset(0, h * 0.02);
    for (var i = 0; i < 3; i++) {
      final rr = w * (0.018 + i * 0.016);
      c.drawArc(
        Rect.fromCircle(center: top + Offset(0, rr * 0.2), radius: rr),
        -math.pi * 0.78,
        math.pi * 0.56,
        false,
        Paint()
          ..color = C.primary.withValues(alpha: 1 - i * 0.28)
          ..style = PaintingStyle.stroke
          ..strokeWidth = w * 0.007
          ..strokeCap = StrokeCap.round,
      );
    }
  }

  @override
  bool shouldRepaint(_LinkPainter old) => old.t != t;
}

// ---------- карточки компьютеров ----------

// ---------- привязанные компьютеры ----------

/// Привязанный ПК для карточки: online - ответил на поиск прямо сейчас, canControl - в правах есть управление.
class HostItem {
  const HostItem({required this.id, required this.name, required this.addr, required this.online, required this.canControl, this.last = false});
  final String id, name, addr;
  final bool online, canControl, last;
  String get ip => addr.replaceFirst(RegExp(r':\d+$'), '');
}

/// Найденный в сети ПК с открытым окном сопряжения.
class Candidate {
  const Candidate(this.name, this.addr);
  final String name, addr;
}

typedef HostTap = void Function(HostItem h);

/// Карточка ПК: название, доступность, «Просмотр» и «Управление» (без права управления неактивна), удаление привязки.
class HostCard extends StatelessWidget {
  const HostCard({super.key, required this.item, required this.onView, required this.onControl, required this.onRemove});
  final HostItem item;
  final HostTap onView, onControl, onRemove;
  @override
  Widget build(BuildContext context) {
    final h = item;
    final title = roomTitle(h.name);
    final compact = layoutOf(MediaQuery.sizeOf(context)) != Layout.wide;
    return _CardShell(
      selected: h.last,
      semantics: '$title, ${h.name}, ${h.online ? 'в сети' : 'не отвечает'}',
      padding: const EdgeInsets.all(16),
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.stretch,
        children: [
          Row(
            crossAxisAlignment: CrossAxisAlignment.start,
            children: [
              Container(
                width: 72,
                height: 60,
                padding: const EdgeInsets.fromLTRB(10, 9, 10, 7),
                decoration: BoxDecoration(color: h.last ? C.primaryLight : C.bg2, borderRadius: BorderRadius.circular(Radii.md)),
                child: MonitorArt(dim: !h.online),
              ),
              const SizedBox(width: 14),
              Expanded(
                child: Column(
                  crossAxisAlignment: CrossAxisAlignment.start,
                  children: [
                    Text(title, style: T.h3, maxLines: 1, overflow: TextOverflow.ellipsis),
                    if (title != h.name) Text(h.name, style: T.small, maxLines: 1, overflow: TextOverflow.ellipsis),
                    const SizedBox(height: 2),
                    Row(
                      children: [
                        _Dot(h.online ? C.success : const Color(0xFFB4B7BD)),
                        const SizedBox(width: 6),
                        Flexible(
                          child: Text(
                            h.online ? (compact ? h.ip : '${h.ip} · в сети') : 'не отвечает', // на телефоне хватает зелёной точки
                            style: T.small,
                            maxLines: 1,
                            overflow: TextOverflow.ellipsis,
                          ),
                        ),
                      ],
                    ),
                    if (!h.canControl) Text('Без управления', style: T.small.copyWith(fontSize: 13), maxLines: 1, overflow: TextOverflow.ellipsis),
                  ],
                ),
              ),
              const SizedBox(width: 8),
              SquareIconButton(icon: Icons.delete_outline_rounded, tooltip: 'Удалить привязку', onPressed: () => onRemove(h)),
            ],
          ),
          const SizedBox(height: 14),
          Row(
            children: [
              Expanded(child: PrimaryButton(label: 'Просмотр', onPressed: () => onView(h), dense: true)),
              const SizedBox(width: 10),
              Expanded(child: SecondaryButton(label: 'Управление', onPressed: h.canControl ? () => onControl(h) : null, dense: true)),
            ],
          ),
        ],
      ),
    );
  }
}

class _CardShell extends StatelessWidget {
  const _CardShell({
    required this.child,
    required this.semantics,
    required this.padding,
    this.selected = false,
  });
  final Widget child;
  final String semantics;
  final EdgeInsets padding;
  final bool selected;
  @override
  Widget build(BuildContext context) {
    final shape = RoundedRectangleBorder(
      borderRadius: BorderRadius.circular(Radii.lg + 2),
      side: BorderSide(color: selected ? C.primary : C.border, width: selected ? 1.5 : 1),
    );
    return Semantics(
      container: true,
      label: semantics,
      child: AnimatedContainer(
        duration: Motion.base,
        curve: Motion.curve,
        decoration: ShapeDecoration(color: selected ? C.primarySurface : C.card, shape: shape, shadows: shadowCard),
        child: Padding(padding: padding, child: child), // карточка не нажимается целиком: у неё свои кнопки
      ),
    );
  }
}

// ---------- пустые состояния ----------

class EmptyState extends StatelessWidget {
  const EmptyState({super.key, required this.onAdd, this.compact = false});
  final bool compact;
  final VoidCallback onAdd;
  @override
  Widget build(BuildContext context) => LayoutBuilder(
    builder: (context, box) {
      // рисунок уступает место тексту и кнопке, если по высоте тесно (телефон боком, доска с плотностью 2)
      final artW = math.min(compact ? 280.0 : 420.0, (box.maxHeight - 260) * 2.3);
      return SingleChildScrollView(
        child: ConstrainedBox(
          constraints: BoxConstraints(minHeight: box.maxHeight.isFinite ? box.maxHeight : 0),
          child: Center(child: _content(artW)),
        ),
      );
    },
  );

  Widget _content(double artW) {
    return ConstrainedBox(
      constraints: const BoxConstraints(maxWidth: 520),
      child: Column(
        mainAxisSize: MainAxisSize.min,
        children: [
          if (artW >= 140) ...[
            SizedBox(width: artW, child: const LinkArt()),
            SizedBox(height: compact ? 20 : 28),
          ],
          Text('Нет привязанных компьютеров', style: compact ? T.h2 : T.h1, textAlign: TextAlign.center),
          const SizedBox(height: 8),
          Text(
            'Компьютер привязывается к доске один раз: на компьютере в CaspianScreen нажмите «Добавить устройство», здесь введите код.',
            style: compact ? T.small : T.lead.copyWith(fontSize: 16),
            textAlign: TextAlign.center,
          ),
          // на телефоне эта же кнопка всегда видна внизу экрана, второй раз её не повторяем
          if (!compact) ...[
            const SizedBox(height: 22),
            PrimaryButton(label: 'Добавить компьютер', icon: Icons.add_rounded, onPressed: onAdd),
          ],
        ],
      ),
    );
  }
}

// ---------- главный экран: привязанные компьютеры ----------

class HostsView extends StatelessWidget {
  const HostsView({
    super.key,
    required this.items,
    required this.onView,
    required this.onControl,
    required this.onAdd,
    required this.onRemove,
    this.deviceIp,
    this.onSetup,
    this.tabs,
  });

  final Widget? tabs; // вкладки «Компьютеры / Файлы» под шапкой
  final List<HostItem> items; // последний выбранный - первым
  final String? deviceIp;
  final HostTap onView, onControl, onRemove;
  final VoidCallback onAdd;
  final VoidCallback? onSetup; // экран «Удалённое управление»

  @override
  Widget build(BuildContext context) {
    final size = MediaQuery.sizeOf(context);
    final layout = layoutOf(size);
    final compact = layout != Layout.wide, landscape = layout == Layout.landscape;
    final pad = compact ? 20.0 : 40.0;
    final online = items.where((h) => h.online).length;
    return ColoredBox(
      color: C.bg2,
      child: SafeArea(
        child: Column(
          crossAxisAlignment: CrossAxisAlignment.stretch,
          children: [
            AppHeader(
              compact: compact,
              trailing: [
                SearchIndicator(count: online, compact: compact),
                if (onSetup != null)
                  compact
                      ? SquareIconButton(icon: Icons.admin_panel_settings_outlined, tooltip: 'Удалённое управление', onPressed: onSetup!)
                      : SecondaryButton(label: 'Удалённое управление', icon: Icons.admin_panel_settings_outlined, onPressed: onSetup),
              ],
            ),
            ?tabs,
            Expanded(
              child: items.isEmpty
                  ? Padding(padding: EdgeInsets.fromLTRB(pad, 0, pad, 24), child: EmptyState(onAdd: onAdd, compact: compact))
                  : CustomScrollView(
                      slivers: [
                        SliverPadding(
                          padding: EdgeInsets.fromLTRB(pad, compact ? 12 : 28, pad, compact ? 16 : 24),
                          sliver: SliverToBoxAdapter(
                            child: Column(
                              crossAxisAlignment: CrossAxisAlignment.start,
                              children: [
                                Text('Ваши компьютеры', style: compact ? (landscape ? T.h2 : T.h1) : T.display),
                                SizedBox(height: compact ? 6 : 8),
                                Text('Выберите, что показать на этой доске', style: compact ? T.small : T.lead),
                              ],
                            ),
                          ),
                        ),
                        SliverPadding(
                          padding: EdgeInsets.fromLTRB(pad, 4, pad, 24),
                          sliver: SliverGrid.builder(
                            gridDelegate: SliverGridDelegateWithMaxCrossAxisExtent(
                              maxCrossAxisExtent: compact ? 640 : 420,
                              mainAxisExtent: 184,
                              crossAxisSpacing: compact ? 12 : 20,
                              mainAxisSpacing: compact ? 12 : 20,
                            ),
                            itemCount: items.length,
                            itemBuilder: (_, i) => Appear(
                              key: ValueKey(items[i].id),
                              index: i,
                              child: HostCard(item: items[i], onView: onView, onControl: onControl, onRemove: onRemove),
                            ),
                          ),
                        ),
                      ],
                    ),
            ),
            Container(
              decoration: const BoxDecoration(
                color: C.bg,
                border: Border(top: BorderSide(color: C.border)),
              ),
              padding: EdgeInsets.symmetric(horizontal: pad, vertical: compact ? 12 : 16),
              child: compact && !landscape
                  ? Column(
                      mainAxisSize: MainAxisSize.min,
                      children: [
                        PrimaryButton(label: 'Добавить компьютер', icon: Icons.add_rounded, onPressed: onAdd, expand: true),
                        const SizedBox(height: 10),
                        DeviceIp(deviceIp),
                      ],
                    )
                  : Row(
                      children: [
                        Expanded(child: Align(alignment: Alignment.centerLeft, child: DeviceIp(deviceIp))),
                        const SizedBox(width: 24),
                        PrimaryButton(label: 'Добавить компьютер', icon: Icons.add_rounded, onPressed: onAdd),
                      ],
                    ),
            ),
          ],
        ),
      ),
    );
  }
}

/// Подтверждение удаления привязки: после него для просмотра нужно новое сопряжение по коду.
Future<bool> confirmRemove(BuildContext context, String name) async {
  final r = await showDialog<bool>(
    context: context,
    barrierColor: const Color(0x661C1D21),
    builder: (ctx) => Dialog(
      shape: RoundedRectangleBorder(borderRadius: BorderRadius.circular(Radii.xl)),
      insetPadding: const EdgeInsets.all(24),
      child: ConstrainedBox(
        constraints: const BoxConstraints(maxWidth: 480),
        child: Padding(
          padding: const EdgeInsets.all(28),
          child: Column(
            mainAxisSize: MainAxisSize.min,
            crossAxisAlignment: CrossAxisAlignment.stretch,
            children: [
              Text('Удалить «$name»?', style: T.h2),
              const SizedBox(height: 8),
              const Text(
                'Доска забудет этот компьютер и перестанет его показывать. Чтобы подключиться снова, понадобится новое сопряжение по коду.',
                style: T.small,
              ),
              const SizedBox(height: 24),
              Wrap(
                alignment: WrapAlignment.end,
                spacing: 12,
                runSpacing: 10,
                children: [
                  SecondaryButton(label: 'Отмена', onPressed: () => Navigator.pop(ctx, false)),
                  PrimaryButton(label: 'Удалить', onPressed: () => Navigator.pop(ctx, true)),
                ],
              ),
            ],
          ),
        ),
      ),
    ),
  );
  return r ?? false;
}

// ---------- сопряжение ----------

InputDecoration _fieldDecoration({required String hint, required IconData icon, String? error}) {
  final border = OutlineInputBorder(borderRadius: BorderRadius.circular(Radii.md), borderSide: const BorderSide(color: C.border, width: 1.5));
  return InputDecoration(
    hintText: hint,
    hintStyle: T.body.copyWith(fontSize: 18, color: const Color(0xFFAAAAAA)),
    filled: true,
    fillColor: C.bg2,
    contentPadding: const EdgeInsets.symmetric(horizontal: 16, vertical: 16),
    prefixIcon: Icon(icon, color: C.text2),
    enabledBorder: border,
    focusedBorder: border.copyWith(borderSide: const BorderSide(color: C.primary, width: 2)),
    errorBorder: border.copyWith(borderSide: const BorderSide(color: C.error, width: 1.5)),
    focusedErrorBorder: border.copyWith(borderSide: const BorderSide(color: C.error, width: 2)),
    errorText: error,
    errorStyle: T.small.copyWith(color: const Color(0xFFC62F2F)),
    errorMaxLines: 2,
  );
}

const _fieldLabel = TextStyle(fontFamily: 'Inter', fontSize: 14, fontWeight: FontWeight.w500, color: C.text);

/// Первичное сопряжение: выбрать найденный ПК с открытым окном сопряжения или ввести адрес, ввести код с экрана ПК.
/// [busy] - ждём, пока на ПК нажмут «Привязать»; [error] - понятный текст отказа от ПК.
class PairView extends StatefulWidget {
  const PairView({super.key, required this.found, required this.onSubmit, required this.onClose, this.busy = false, this.error, this.deviceIp, this.sas, this.onCancel});
  final List<Candidate> found;
  final void Function(String addr, String code) onSubmit;
  final VoidCallback onClose;
  final bool busy;
  final String? error;
  final String? deviceIp;
  final String? sas; // 4 цифры сверки с окном подтверждения на ПК (docs/PROTOCOL.md §5 п.4а)
  final VoidCallback? onCancel;
  @override
  State<PairView> createState() => _PairViewState();
}

class _PairViewState extends State<PairView> {
  final addrC = TextEditingController(), codeC = TextEditingController();
  String? addrError, codeError;

  @override
  void dispose() {
    addrC.dispose();
    codeC.dispose();
    super.dispose();
  }

  void _submit() {
    final a = parseAddress(addrC.text);
    final ok = RegExp(r'^\d{6}$').hasMatch(codeC.text.trim());
    setState(() {
      addrError = a != null ? null : (addrC.text.trim().isEmpty ? 'Выберите компьютер или введите его IP-адрес' : 'Адрес не похож на IP. Пример: 192.168.0.10');
      codeError = ok ? null : 'Введите 6 цифр кода с экрана компьютера';
    });
    if (a != null && ok) widget.onSubmit(a, codeC.text.trim());
  }

  @override
  Widget build(BuildContext context) {
    final compact = layoutOf(MediaQuery.sizeOf(context)) != Layout.wide;
    return PopScope(
      canPop: !widget.busy,
      child: ColoredBox(
        color: C.bg2,
        child: SafeArea(
          child: Column(
            crossAxisAlignment: CrossAxisAlignment.stretch,
            children: [
              AppHeader(
                compact: compact,
                trailing: [
                  SecondaryButton(label: 'Назад', icon: compact ? null : Icons.arrow_back_rounded, onPressed: widget.busy ? null : widget.onClose, dense: compact),
                ],
              ),
              Expanded(
                child: Center(
                  child: SingleChildScrollView(
                    padding: EdgeInsets.symmetric(horizontal: compact ? 20 : 40, vertical: 16),
                    child: ConstrainedBox(
                      constraints: const BoxConstraints(maxWidth: 640),
                      child: widget.busy ? _waiting(compact) : _form(compact),
                    ),
                  ),
                ),
              ),
              Padding(padding: const EdgeInsets.only(bottom: 16), child: Center(child: DeviceIp(widget.deviceIp))),
            ],
          ),
        ),
      ),
    );
  }

  Widget _waiting(bool compact) => Column(
    mainAxisSize: MainAxisSize.min,
    children: [
      const SizedBox.square(dimension: 44, child: CircularProgressIndicator(strokeWidth: 4, color: C.primary)),
      const SizedBox(height: 24),
      Text('Ждём подтверждения на компьютере', style: compact ? T.h2 : T.h1, textAlign: TextAlign.center),
      const SizedBox(height: 8),
      Text(
        'На экране компьютера нажмите «Привязать» для этой доски. Ожидание — до полутора минут.',
        style: compact ? T.small : T.lead.copyWith(fontSize: 16),
        textAlign: TextAlign.center,
      ),
      if (widget.sas != null) ...[
        const SizedBox(height: 24),
        Text('Код на ПК должен совпадать', style: T.body.copyWith(fontWeight: FontWeight.w600), textAlign: TextAlign.center),
        const SizedBox(height: 4),
        Semantics(
          label: 'Код сверки ${widget.sas!.split('').join(' ')}',
          child: Text(widget.sas!, style: T.display.copyWith(letterSpacing: 8, color: C.primary), textAlign: TextAlign.center),
        ),
        const SizedBox(height: 4),
        Text('Если цифры другие, не привязывайте и нажмите «Отмена».', style: T.small, textAlign: TextAlign.center),
      ],
      if (widget.onCancel != null) ...[
        const SizedBox(height: 24),
        SecondaryButton(label: 'Отмена', onPressed: widget.onCancel),
      ],
    ],
  );

  Widget _form(bool compact) {
    final sel = parseAddress(addrC.text);
    return Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        Text('Добавить компьютер', style: compact ? T.h1 : T.display),
        const SizedBox(height: 8),
        Text(
          '1. На компьютере откройте CaspianScreen и нажмите «Добавить устройство».\n'
          '2. Выберите компьютер ниже или введите его адрес.\n'
          '3. Введите 6-значный код с экрана компьютера и нажмите «Привязать».',
          style: compact ? T.small : T.lead.copyWith(fontSize: 16),
        ),
        const SizedBox(height: 20),
        Text('С открытым окном сопряжения', style: T.meta.copyWith(color: C.text, fontSize: 14)),
        const SizedBox(height: 8),
        if (widget.found.isEmpty)
          const Text('Пока не найдены. Откройте окно сопряжения на компьютере или введите его адрес вручную.', style: T.small)
        else
          Wrap(
            spacing: 10,
            runSpacing: 10,
            children: [for (final c in widget.found) _chip(c, sel == c.addr)],
          ),
        const SizedBox(height: 20),
        const Text('IP-адрес компьютера', style: _fieldLabel),
        const SizedBox(height: 8),
        TextField(
          controller: addrC,
          keyboardType: const TextInputType.numberWithOptions(decimal: true),
          textInputAction: TextInputAction.next,
          onChanged: (_) => setState(() => addrError = null),
          style: T.body.copyWith(fontSize: 18, fontWeight: FontWeight.w500, letterSpacing: 0.3),
          decoration: _fieldDecoration(hint: '192.168.0.10', icon: Icons.computer_rounded, error: addrError),
        ),
        const SizedBox(height: 16),
        const Text('Код с экрана компьютера', style: _fieldLabel),
        const SizedBox(height: 8),
        TextField(
          controller: codeC,
          keyboardType: TextInputType.number,
          textInputAction: TextInputAction.go,
          inputFormatters: [FilteringTextInputFormatter.digitsOnly, LengthLimitingTextInputFormatter(6)],
          onChanged: (_) => setState(() => codeError = null),
          onSubmitted: (_) => _submit(),
          style: T.body.copyWith(fontSize: 22, fontWeight: FontWeight.w600, letterSpacing: 6),
          decoration: _fieldDecoration(hint: '000000', icon: Icons.pin_outlined, error: codeError),
        ),
        if (widget.error != null) ...[
          const SizedBox(height: 16),
          Container(
            padding: const EdgeInsets.symmetric(horizontal: 14, vertical: 12),
            decoration: BoxDecoration(color: const Color(0xFFFDECEC), borderRadius: BorderRadius.circular(Radii.md)),
            child: Row(
              crossAxisAlignment: CrossAxisAlignment.start,
              children: [
                const Icon(Icons.error_outline_rounded, size: 20, color: Color(0xFFC62F2F)),
                const SizedBox(width: 10),
                Expanded(child: Text(widget.error!, style: T.small.copyWith(color: const Color(0xFF8E1F1F)))),
              ],
            ),
          ),
        ],
        const SizedBox(height: 24),
        PrimaryButton(label: 'Привязать', icon: Icons.link_rounded, onPressed: _submit, expand: true),
      ],
    );
  }

  Widget _chip(Candidate c, bool selected) => Semantics(
    button: true,
    selected: selected,
    label: '${c.name}, ${c.addr}',
    child: Material(
      color: selected ? C.primarySurface : C.bg,
      shape: RoundedRectangleBorder(
        borderRadius: BorderRadius.circular(Radii.md),
        side: BorderSide(color: selected ? C.primary : C.border, width: selected ? 1.5 : 1),
      ),
      child: InkWell(
        customBorder: RoundedRectangleBorder(borderRadius: BorderRadius.circular(Radii.md)),
        onTap: () => setState(() {
          addrC.text = c.addr;
          addrError = null;
        }),
        child: Padding(
          padding: const EdgeInsets.symmetric(horizontal: 14, vertical: 10),
          child: Row(
            mainAxisSize: MainAxisSize.min,
            children: [
              const Icon(Icons.computer_rounded, size: 20, color: C.orangeText),
              const SizedBox(width: 10),
              Flexible(
                child: Column(
                  crossAxisAlignment: CrossAxisAlignment.start,
                  mainAxisSize: MainAxisSize.min,
                  children: [
                    Text(c.name, style: T.body.copyWith(fontWeight: FontWeight.w600), maxLines: 1, overflow: TextOverflow.ellipsis),
                    Text(c.addr, style: T.small, maxLines: 1, overflow: TextOverflow.ellipsis),
                  ],
                ),
              ),
            ],
          ),
        ),
      ),
    ),
  );
}

// ---------- пояснение на весь экран ----------

/// Отзыв привязки, блокировка, истёкший срок, несовместимая версия: что случилось и что делать.
class NoticeView extends StatelessWidget {
  const NoticeView({super.key, required this.title, required this.text, required this.button, required this.onClose});
  final String title, text, button;
  final VoidCallback onClose;
  @override
  Widget build(BuildContext context) {
    final compact = layoutOf(MediaQuery.sizeOf(context)) != Layout.wide;
    return ColoredBox(
      color: C.bg2,
      child: SafeArea(
        child: Center(
          child: SingleChildScrollView(
            padding: EdgeInsets.all(compact ? 24 : 48),
            child: ConstrainedBox(
              constraints: const BoxConstraints(maxWidth: 560),
              child: Column(
                mainAxisSize: MainAxisSize.min,
                children: [
                  Container(
                    width: 72,
                    height: 72,
                    decoration: const BoxDecoration(color: C.primaryLight, shape: BoxShape.circle),
                    child: const Icon(Icons.link_off_rounded, size: 34, color: C.orangeText),
                  ),
                  const SizedBox(height: 24),
                  Text(title, style: compact ? T.h1 : T.display, textAlign: TextAlign.center),
                  const SizedBox(height: 10),
                  Text(text, style: compact ? T.small : T.lead.copyWith(fontSize: 16), textAlign: TextAlign.center),
                  const SizedBox(height: 28),
                  PrimaryButton(label: button, onPressed: onClose),
                ],
              ),
            ),
          ),
        ),
      ),
    );
  }
}

// ---------- подключение ----------

class ConnectingView extends StatelessWidget {
  const ConnectingView({
    super.key,
    required this.name,
    required this.addr,
    required this.lost,
    required this.status,
    required this.onChange,
    this.detail = '',
    this.deviceIp,
  });

  final String? name; // имя ПК; null - адрес введён вручную
  final String? addr;
  final bool lost; // связь была или попытка не удалась: ждём, пока ПК станет доступен
  final String status; // что происходит сейчас, по реальным событиям плеера и поиска
  final String detail; // пояснение мелким шрифтом
  final String? deviceIp;
  final VoidCallback onChange;

  @override
  Widget build(BuildContext context) {
    final size = MediaQuery.sizeOf(context);
    final layout = layoutOf(size);
    final compact = layout != Layout.wide;
    final title = name != null ? roomTitle(name!) : (addr ?? 'Компьютер');
    final sub = [
      if (name != null && title != name) name!,
      if (addr != null && title != addr) addr!.replaceFirst(RegExp(r':8765$'), ''),
    ].join(' · ');
    final art = layout == Layout.landscape
        ? const SizedBox.shrink()
        : ConstrainedBox(
            constraints: BoxConstraints(maxWidth: compact ? 300 : 460),
            child: const LinkArt(animate: true),
          );
    return ColoredBox(
      color: C.bg,
      child: SafeArea(
        child: Column(
          crossAxisAlignment: CrossAxisAlignment.stretch,
          children: [
            AppHeader(
              compact: compact,
              trailing: [
                SecondaryButton(
                  label: 'Сменить ПК',
                  icon: compact ? null : Icons.swap_horiz_rounded,
                  onPressed: onChange,
                  dense: compact,
                ),
              ],
            ),
            Expanded(
              child: Center(
                child: SingleChildScrollView(
                  padding: EdgeInsets.symmetric(horizontal: compact ? 24 : 48, vertical: 16),
                  child: ConstrainedBox(
                    constraints: const BoxConstraints(maxWidth: 640),
                    child: Column(
                      mainAxisSize: MainAxisSize.min,
                      children: [
                        art,
                        SizedBox(height: compact ? 24 : 36),
                        Text(
                          lost ? 'Восстанавливаем подключение' : 'Подключение к компьютеру',
                          style: T.meta.copyWith(fontSize: compact ? 14 : 16, color: C.orangeText),
                          textAlign: TextAlign.center,
                        ),
                        const SizedBox(height: 8),
                        Text(
                          title,
                          style: compact ? T.h1 : T.display,
                          textAlign: TextAlign.center,
                          maxLines: 2,
                          overflow: TextOverflow.ellipsis,
                        ),
                        if (sub.isNotEmpty) ...[
                          const SizedBox(height: 6),
                          Text(sub, style: compact ? T.small : T.lead.copyWith(fontSize: 16), textAlign: TextAlign.center),
                        ],
                        SizedBox(height: compact ? 24 : 32),
                        SizedBox(
                          width: compact ? 200 : 280,
                          child: ClipRRect(
                            borderRadius: BorderRadius.circular(2),
                            child: const LinearProgressIndicator(minHeight: 4, color: C.primary, backgroundColor: C.primaryLight),
                          ),
                        ),
                        const SizedBox(height: 14),
                        AnimatedSwitcher(
                          duration: Motion.base,
                          child: Text(status, key: ValueKey(status), style: T.body, textAlign: TextAlign.center),
                        ),
                        if (lost) ...[
                          const SizedBox(height: 6),
                          const Text(
                            'Трансляция продолжится автоматически, когда компьютер станет доступен.',
                            style: T.small,
                            textAlign: TextAlign.center,
                          ),
                        ],
                        if (detail.isNotEmpty) ...[
                          const SizedBox(height: 10),
                          Text(
                            detail,
                            style: T.small.copyWith(fontSize: 13),
                            textAlign: TextAlign.center,
                            maxLines: 3,
                            overflow: TextOverflow.ellipsis,
                          ),
                        ],
                      ],
                    ),
                  ),
                ),
              ),
            ),
            Padding(
              padding: const EdgeInsets.only(bottom: 16),
              child: Center(child: DeviceIp(deviceIp)),
            ),
          ],
        ),
      ),
    );
  }
}

// ---------- панель поверх трансляции ----------

/// Тёмная плашка сверху по касанию. Не размывает картинку: обычный полупрозрачный фон.
class StreamOverlay extends StatelessWidget {
  const StreamOverlay({
    super.key,
    required this.visible,
    required this.title,
    required this.onChange,
    this.stats = '',
    this.note = '',
    this.deviceIp,
    this.onControl,
  });

  final VoidCallback? onControl; // «Управление»: есть, только если у ПК есть это право
  final bool visible;
  final String title;
  final String note; // пометка режима, например «Управление: касания появятся позже»
  final String stats; // разрешение, к/с, пропущенные кадры - если плеер их отдал
  final String? deviceIp;
  final VoidCallback onChange;

  @override
  Widget build(BuildContext context) {
    final compact = MediaQuery.sizeOf(context).width < 600;
    final info = Column(
      crossAxisAlignment: CrossAxisAlignment.start,
      mainAxisSize: MainAxisSize.min,
      children: [
        Text(
          title,
          style: T.h3.copyWith(color: Colors.white, fontSize: compact ? 16 : 18),
          maxLines: 1,
          overflow: TextOverflow.ellipsis,
        ),
        const SizedBox(height: 3),
        Row(
          children: [
            const _Dot(C.success),
            const SizedBox(width: 6),
            Flexible(
              child: Text(
                stats.isEmpty ? 'Трансляция идёт' : 'Трансляция идёт · $stats',
                style: T.meta.copyWith(color: Colors.white.withValues(alpha: 0.72)),
                maxLines: compact ? 2 : 1,
                overflow: TextOverflow.ellipsis,
              ),
            ),
          ],
        ),
        if (note.isNotEmpty) ...[
          const SizedBox(height: 3),
          Text(note, style: T.meta.copyWith(color: const Color(0xFFFFB877)), maxLines: 2, overflow: TextOverflow.ellipsis),
        ],
        if (!compact || deviceIp != null) ...[const SizedBox(height: 4), DeviceIp(deviceIp, dark: true)],
      ],
    );
    final change = PrimaryButton(label: 'Сменить ПК', icon: Icons.swap_horiz_rounded, onPressed: onChange);
    final control = onControl == null ? null : SecondaryButton(label: 'Управление', icon: Icons.touch_app_rounded, onPressed: onControl);
    final button = compact
        ? Column(crossAxisAlignment: CrossAxisAlignment.stretch, mainAxisSize: MainAxisSize.min, children: [?control, if (control != null) const SizedBox(height: 8), change])
        : Row(mainAxisSize: MainAxisSize.min, children: [?control, if (control != null) const SizedBox(width: 12), change]);
    return IgnorePointer(
      ignoring: !visible,
      child: AnimatedOpacity(
        opacity: visible ? 1 : 0,
        duration: Motion.base,
        curve: Motion.curve,
        child: AnimatedSlide(
          offset: visible ? Offset.zero : const Offset(0, -0.25),
          duration: Motion.base,
          curve: Motion.curve,
          child: SafeArea(
            bottom: false,
            child: Align(
              alignment: Alignment.topCenter,
              child: Container(
                margin: EdgeInsets.all(compact ? 12 : 24),
                constraints: const BoxConstraints(maxWidth: 980),
                padding: EdgeInsets.fromLTRB(compact ? 14 : 18, 14, 14, 14),
                decoration: BoxDecoration(
                  color: C.ink.withValues(alpha: 0.88),
                  borderRadius: BorderRadius.circular(Radii.xl - 4),
                  border: Border.all(color: Colors.white.withValues(alpha: 0.08)),
                ),
                child: compact
                    ? Column(
                        crossAxisAlignment: CrossAxisAlignment.stretch,
                        mainAxisSize: MainAxisSize.min,
                        children: [
                          Row(
                            children: [
                              const CaspianLogo(size: 32),
                              const SizedBox(width: 12),
                              Expanded(child: info),
                            ],
                          ),
                          const SizedBox(height: 12),
                          button,
                        ],
                      )
                    : Row(
                        children: [
                          const CaspianLogo(size: 40),
                          const SizedBox(width: 14),
                          Expanded(child: info),
                          const SizedBox(width: 16),
                          button,
                        ],
                      ),
              ),
            ),
          ),
        ),
      ),
    );
  }
}

/// Квадратная кнопка со значком: 48 dp, для шапки телефона, где не помещается подпись.
class SquareIconButton extends StatelessWidget {
  const SquareIconButton({super.key, required this.icon, required this.tooltip, required this.onPressed});
  final IconData icon;
  final String tooltip;
  final VoidCallback onPressed;
  @override
  Widget build(BuildContext context) => Tooltip(
    message: tooltip,
    child: Semantics(
      button: true,
      label: tooltip,
      child: SizedBox.square(
        dimension: 48,
        child: OutlinedButton(
          onPressed: onPressed,
          style: OutlinedButton.styleFrom(
            padding: EdgeInsets.zero,
            backgroundColor: C.bg,
            foregroundColor: C.orangeText,
            side: const BorderSide(color: C.border, width: 1.5),
            shape: RoundedRectangleBorder(borderRadius: BorderRadius.circular(Radii.md)),
          ),
          child: Icon(icon, size: 22),
        ),
      ),
    ),
  );
}

// ---------- удалённое управление: настройка без ADB ----------

class SetupStatus {
  const SetupStatus({
    this.control = false,
    this.capture = false,
    this.overlay = false,
    this.paired = false,
    this.name = '',
    this.xiaomi = false,
    this.canBright = false,
    this.canInstall = false,
  });
  final bool control, capture, overlay, paired;
  final bool canBright, canInstall; // необязательные: яркость и обновление приложения с ПК
  final bool xiaomi; // MIUI: свои разрешения на окна из фона и экран блокировки
  final String name; // имя устройства, как его видит администратор
}

/// Один раз на доске: служба управления, показ экрана, автозапуск, сопряжение с ПК админа по коду.
class SetupView extends StatelessWidget {
  const SetupView({
    super.key,
    required this.status,
    required this.onClose,
    required this.onAccessibility,
    required this.onAppInfo,
    required this.onCapture,
    required this.onOverlay,
    required this.onShowCode,
    this.onMiui,
    this.onWriteSettings,
    this.onInstallSources,
    this.code,
    this.note = '',
    this.deviceIp,
  });

  final SetupStatus status;
  final String? code; // код сопряжения на экране, null - не показан
  final String note; // итог сопряжения: «Подключено» или «код больше не действует»
  final String? deviceIp;
  final VoidCallback onClose, onAccessibility, onAppInfo, onCapture, onOverlay, onShowCode;
  final VoidCallback? onMiui, onWriteSettings, onInstallSources;

  @override
  Widget build(BuildContext context) {
    final compact = layoutOf(MediaQuery.sizeOf(context)) != Layout.wide;
    final st = status;
    final steps = [
      _Step(
        n: 1,
        done: st.control,
        title: 'Служба управления',
        text: 'Администратор сможет нажимать на экран, вводить текст, перезагружать и выключать устройство. '
            'В настройках откройте «CaspianScreen: управление» и включите.',
        hint: 'Переключатель серый? Откройте «О приложении» → ⋮ → «Разрешить ограниченные настройки» и вернитесь.',
        action: SecondaryButton(label: 'Открыть настройки', icon: Icons.open_in_new_rounded, onPressed: onAccessibility),
        extra: TextButton(
          onPressed: onAppInfo,
          style: TextButton.styleFrom(foregroundColor: C.orangeText, minimumSize: const Size(0, 48)),
          child: const Text('О приложении', style: TextStyle(fontFamily: 'Inter', fontWeight: FontWeight.w600, fontSize: 15)),
        ),
        compact: compact,
      ),
      _Step(
        n: 2,
        done: st.capture,
        title: 'Показ экрана администратору',
        text: 'Android спрашивает разрешение при каждом запуске приложения. Когда служба управления включена, '
            'приложение подтверждает его само, подходить к устройству не нужно.',
        action: SecondaryButton(label: 'Разрешить', icon: Icons.screen_share_outlined, onPressed: onCapture),
        compact: compact,
      ),
      _Step(
        n: 3,
        done: st.overlay,
        title: 'Запуск вместе с устройством',
        text: 'Разрешение «Поверх других окон»: без него Android не даёт приложению открыться после включения.',
        action: SecondaryButton(label: 'Разрешить', icon: Icons.power_settings_new_rounded, onPressed: onOverlay),
        compact: compact,
      ),
      if (st.xiaomi)
        _Step(
          n: 4,
          done: false, // состояние этих разрешений MIUI не сообщает приложениям
          title: 'Разрешения Xiaomi',
          text: 'MIUI отдельно запрещает приложениям открываться из фона и поверх экрана блокировки. Без этого не работают '
              'автозапуск, «Разбудить экран» и «Показать экран этого ПК». В «Другие разрешения» включите '
              '«Отображать всплывающие окна, когда запущено в фоновом режиме» и «Экран блокировки».',
          hint: 'Проверить эти разрешения приложение не может: включите их один раз вручную.',
          action: SecondaryButton(label: 'Открыть разрешения', icon: Icons.open_in_new_rounded, onPressed: onMiui),
          compact: compact,
        ),
      _Step(
        n: st.xiaomi ? 5 : 4,
        done: st.paired && code == null,
        title: 'Подключение к ПК администратора',
        text: st.paired
            ? 'Устройство подключено. Чтобы подключить его к другому ПК, покажите новый код.'
            : 'На устройстве появится код. Администратор вводит его у себя, и дальше всё работает по Wi-Fi.',
        action: code == null
            ? (st.paired
                ? SecondaryButton(label: 'Новый код', icon: Icons.pin_outlined, onPressed: onShowCode)
                : PrimaryButton(label: 'Показать код', icon: Icons.pin_outlined, onPressed: onShowCode))
            : null,
        doneAction: st.paired,
        compact: compact,
        below: code == null && note.isNotEmpty ? _Note(note, ok: st.paired) : null,
      ),
    ];
    final extra = [
      _Step(
        n: steps.length + 1,
        done: st.canBright,
        title: 'Яркость с ПК (необязательно)',
        text: 'Администратор сможет менять яркость и затемнять экран. В настройках включите «Изменение системных настроек».',
        action: SecondaryButton(label: 'Разрешить', icon: Icons.brightness_6_outlined, onPressed: onWriteSettings),
        compact: compact,
      ),
      _Step(
        n: steps.length + 2,
        done: st.canInstall,
        title: 'Обновление с ПК (необязательно)',
        text: 'Новые версии CaspianScreen администратор ставит со своего ПК, без кабеля. '
            'В настройках включите «Разрешить установку из этого источника».',
        action: SecondaryButton(label: 'Разрешить', icon: Icons.system_update_outlined, onPressed: onInstallSources),
        compact: compact,
      ),
    ];
    steps.addAll(extra);
    return ColoredBox(
      color: C.bg2,
      child: SafeArea(
        child: Column(
          crossAxisAlignment: CrossAxisAlignment.stretch,
          children: [
            AppHeader(
              compact: compact,
              trailing: [SecondaryButton(label: 'Готово', icon: compact ? null : Icons.check_rounded, onPressed: onClose, dense: compact)],
            ),
            Expanded(
              child: SingleChildScrollView(
                padding: EdgeInsets.fromLTRB(compact ? 20 : 40, compact ? 8 : 20, compact ? 20 : 40, 32),
                child: Center(
                  child: ConstrainedBox(
                    constraints: const BoxConstraints(maxWidth: 880),
                    child: Column(
                      crossAxisAlignment: CrossAxisAlignment.stretch,
                      children: [
                        Text('Удалённое управление', style: compact ? T.h1 : T.display),
                        const SizedBox(height: 8),
                        Text(
                          'Настраивается один раз на этом устройстве. После этого администратор видит его экран '
                          'и управляет им со своего ПК по Wi-Fi, без кабеля.',
                          style: compact ? T.small : T.lead,
                        ),
                        const SizedBox(height: 24),
                        // код - сразу под заголовком: его читают издалека, прокручивать к нему не должно быть нужно
                        if (code != null) ...[_CodePanel(code: code!, name: st.name, ip: deviceIp), const SizedBox(height: 16)],
                        for (final (i, s) in steps.indexed) ...[if (i > 0) const SizedBox(height: 12), s],
                      ],
                    ),
                  ),
                ),
              ),
            ),
          ],
        ),
      ),
    );
  }
}

class _Step extends StatelessWidget {
  const _Step({
    required this.n,
    required this.done,
    required this.title,
    required this.text,
    required this.compact,
    this.action,
    this.extra,
    this.hint,
    this.below,
    this.doneAction = false,
  });
  final int n;
  final bool done, compact;
  final bool doneAction; // кнопку показываем и у выполненного шага (новый код)
  final String title, text;
  final String? hint;
  final Widget? action, extra, below;

  @override
  Widget build(BuildContext context) {
    final mark = AnimatedContainer(
      duration: Motion.base,
      width: 40,
      height: 40,
      alignment: Alignment.center,
      decoration: BoxDecoration(color: done ? C.successBg : C.primaryLight, shape: BoxShape.circle),
      child: done
          ? const Icon(Icons.check_rounded, color: C.successText, size: 24)
          : Text('$n', style: T.h3.copyWith(color: C.orangeText)),
    );
    final showAction = action != null && (!done || doneAction);
    final actions = [
      if (done && !doneAction)
        Container(
          padding: const EdgeInsets.symmetric(horizontal: 12, vertical: 6),
          decoration: BoxDecoration(color: C.successBg, borderRadius: BorderRadius.circular(99)),
          child: Text('Готово', style: T.meta.copyWith(color: C.successText)),
        ),
      if (showAction) action!,
      if (!done && extra != null) extra!,
    ];
    final body = Column(
      crossAxisAlignment: CrossAxisAlignment.start,
      children: [
        Text(title, style: T.h3.copyWith(fontSize: compact ? 17 : 19)),
        const SizedBox(height: 4),
        Text(text, style: T.small.copyWith(fontSize: compact ? 14 : 15)),
        if (hint != null && !done) ...[const SizedBox(height: 6), Text(hint!, style: T.small.copyWith(fontSize: 13))],
        if (compact && actions.isNotEmpty) ...[const SizedBox(height: 12), Wrap(spacing: 8, runSpacing: 8, crossAxisAlignment: WrapCrossAlignment.center, children: actions)],
        if (below != null) ...[const SizedBox(height: 14), below!],
      ],
    );
    return Container(
      padding: EdgeInsets.all(compact ? 16 : 20),
      decoration: BoxDecoration(
        color: C.card,
        borderRadius: BorderRadius.circular(Radii.lg + 2),
        border: Border.all(color: C.border),
        boxShadow: shadowCard,
      ),
      child: Row(
        crossAxisAlignment: CrossAxisAlignment.start,
        children: [
          mark,
          SizedBox(width: compact ? 14 : 18),
          Expanded(child: body),
          if (!compact && actions.isNotEmpty) ...[
            const SizedBox(width: 20),
            Column(crossAxisAlignment: CrossAxisAlignment.end, children: [for (final a in actions) Padding(padding: const EdgeInsets.only(bottom: 4), child: a)]),
          ],
        ],
      ),
    );
  }
}

/// Код сопряжения крупно: его читают с доски и вводят на ПК администратора.
class _CodePanel extends StatelessWidget {
  const _CodePanel({required this.code, required this.name, this.ip});
  final String code, name;
  final String? ip;
  @override
  Widget build(BuildContext context) => Container(
    width: double.infinity,
    padding: const EdgeInsets.all(20),
    decoration: BoxDecoration(
      color: C.primarySurface,
      borderRadius: BorderRadius.circular(Radii.lg),
      border: Border.all(color: C.primary, width: 1.5),
    ),
    child: Column(
      crossAxisAlignment: CrossAxisAlignment.start,
      children: [
        Text('Код для администратора', style: T.meta.copyWith(color: C.orangeText)),
        const SizedBox(height: 6),
        Semantics(
          label: 'Код ${code.split('').join(' ')}',
          child: FittedBox(
            fit: BoxFit.scaleDown,
            alignment: Alignment.centerLeft,
            child: Text(
              '${code.substring(0, 3)} ${code.substring(3)}',
              style: T.display.copyWith(fontSize: 56, letterSpacing: 6, fontFeatures: const [FontFeature.tabularFigures()]),
            ),
          ),
        ),
        const SizedBox(height: 10),
        Text(
          'На ПК администратора: CaspianScreen → «Устройства» → «Подключить устройство» → «По коду». '
          'Выберите «$name»${ip == null ? '' : ' ($ip)'} и введите код.',
          style: T.small.copyWith(color: C.text),
        ),
        const SizedBox(height: 4),
        const Text('Код действует 10 минут. После 5 неверных попыток понадобится новый.', style: T.small),
        const SizedBox(height: 12),
        Row(
          children: [
            const SizedBox.square(dimension: 16, child: CircularProgressIndicator(strokeWidth: 2, color: C.primary)),
            const SizedBox(width: 10),
            Flexible(child: Text('Ждём подключения…', style: T.small.copyWith(color: C.text))),
          ],
        ),
      ],
    ),
  );
}

class _Note extends StatelessWidget {
  const _Note(this.text, {required this.ok});
  final String text;
  final bool ok;
  @override
  Widget build(BuildContext context) => Container(
    width: double.infinity,
    padding: const EdgeInsets.symmetric(horizontal: 14, vertical: 12),
    decoration: BoxDecoration(color: ok ? C.successBg : C.bg2, borderRadius: BorderRadius.circular(Radii.md)),
    child: Row(
      children: [
        Icon(ok ? Icons.check_circle_rounded : Icons.info_outline_rounded, size: 20, color: ok ? C.successText : C.text2),
        const SizedBox(width: 10),
        Expanded(child: Text(text, style: T.small.copyWith(color: ok ? C.successText : C.text))),
      ],
    ),
  );
}

// ---------- сообщение администратора ----------

/// Сообщение админа на весь экран («Урок окончен», объявление). Поверх всего, включая трансляцию.
class MessageView extends StatelessWidget {
  const MessageView({super.key, required this.text, required this.onClose});
  final String text;
  final VoidCallback onClose;

  @override
  Widget build(BuildContext context) {
    final compact = layoutOf(MediaQuery.sizeOf(context)) != Layout.wide;
    return Material(
      color: C.bg,
      child: SafeArea(
        child: Column(
          crossAxisAlignment: CrossAxisAlignment.stretch,
          children: [
            AppHeader(
              compact: compact,
              trailing: [SecondaryButton(label: 'Закрыть', icon: compact ? null : Icons.close_rounded, onPressed: onClose, dense: compact)],
            ),
            Expanded(
              child: LayoutBuilder(
                builder: (context, box) {
                  final w = math.max(100.0, box.maxWidth - (compact ? 48 : 160));
                  return Center(
                    child: Padding(
                      padding: EdgeInsets.symmetric(horizontal: compact ? 24 : 80, vertical: 24),
                      child: Column(
                        mainAxisSize: MainAxisSize.min,
                        children: [
                          Container(
                            padding: const EdgeInsets.symmetric(horizontal: 14, vertical: 6),
                            decoration: BoxDecoration(color: C.primaryLight, borderRadius: BorderRadius.circular(99)),
                            child: Text('Сообщение администратора', style: T.meta.copyWith(color: C.orangeText, fontSize: compact ? 13 : 16)),
                          ),
                          SizedBox(height: compact ? 20 : 32),
                          // длинный текст уменьшается, чтобы поместиться целиком, короткий - крупно
                          ConstrainedBox(
                            constraints: BoxConstraints(maxHeight: math.max(80.0, box.maxHeight - 160)),
                            child: FittedBox(
                              fit: BoxFit.scaleDown,
                              child: SizedBox(
                                width: w,
                                child: Text(
                                  text,
                                  textAlign: TextAlign.center,
                                  style: T.display.copyWith(fontSize: compact ? 34 : 64, height: 1.2),
                                ),
                              ),
                            ),
                          ),
                        ],
                      ),
                    ),
                  );
                },
              ),
            ),
          ],
        ),
      ),
    );
  }
}
