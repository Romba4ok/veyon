// Визуальная проверка: каждый экран на телефоне, планшете и доске, с настоящими шрифтами.
// Снимки - build/screens/*.png. Переполнение текста или вёрстки роняет тест.
import 'dart:io';
import 'dart:ui' as ui;

import 'package:board_viewer/control_ui.dart';
import 'package:board_viewer/setup.dart';
import 'package:board_viewer/ui.dart';
import 'package:flutter/material.dart';
import 'package:flutter/rendering.dart';
import 'package:flutter/services.dart';
import 'package:flutter_test/flutter_test.dart';

const sizes = {
  'phone-360x800': (Size(360, 800), 2.0),
  'phone-412x915': (Size(412, 915), 2.0),
  'phone-land-800x360': (Size(800, 360), 2.0),
  'tablet-1280x720': (Size(1280, 720), 1.0),
  'board-1920x1080': (Size(1920, 1080), 1.0),
  'board-4k-3840x2160': (Size(3840, 2160), 1.0),
  'board-hidpi-960x540': (Size(960, 540), 2.0), // доска, которая сообщает плотность 2
};

const hosts = [
  HostItem(id: 'a1', name: 'teacher-605', addr: '192.168.0.108:8765', online: true, canControl: true, last: true),
  HostItem(id: 'a2', name: 'teacher-212', addr: '192.168.0.31:8765', online: true, canControl: false),
  HostItem(id: 'a3', name: 'Кабинет 301', addr: '192.168.0.45:8765', online: false, canControl: true),
  HostItem(id: 'a4', name: 'library-pc', addr: '192.168.0.77:8766', online: true, canControl: true),
  HostItem(id: 'a5', name: 'teacher-108', addr: '192.168.0.12:8765', online: false, canControl: false),
];

final many = [
  ...hosts,
  const HostItem(id: 'b0', name: 'Кабинет-информатики-и-робототехники-1204-левый-компьютер', addr: '192.168.100.254:8784', online: true, canControl: true),
  for (var i = 0; i < 9; i++) HostItem(id: 'c$i', name: 'teacher-${401 + i}', addr: '192.168.0.${150 + i}:8765', online: i.isEven, canControl: i % 3 != 0),
];

Future<void> loadFonts() async {
  Future<ByteData> bytes(String p) async => ByteData.view((await File(p).readAsBytes()).buffer);
  final inter = FontLoader('Inter');
  for (final f in ['Regular', 'Medium', 'SemiBold']) {
    inter.addFont(bytes('assets/fonts/Inter-$f.ttf'));
  }
  await inter.load();
  final root = Platform.environment['FLUTTER_ROOT'] ?? 'C:/flutter';
  final icons = File('$root/bin/cache/artifacts/material_fonts/materialicons-regular.otf');
  if (icons.existsSync()) await (FontLoader('MaterialIcons')..addFont(bytes(icons.path))).load();
}

final shot = GlobalKey();

Widget app(Widget home) => RepaintBoundary(
      key: shot,
      child: MaterialApp(
        debugShowCheckedModeBanner: false,
        theme: caspianTheme(),
        builder: adaptiveScale,
        home: Scaffold(body: home),
      ),
    );

/// Подставная «трансляция»: картинка рабочего стола для снимка панели поверх неё.
class FakeVideo extends StatelessWidget {
  const FakeVideo({super.key});
  @override
  Widget build(BuildContext context) => const DecoratedBox(
        decoration: BoxDecoration(
          gradient: LinearGradient(colors: [Color(0xFF1F4E8C), Color(0xFF5BA3E0), Color(0xFFE9F2FB)], begin: Alignment.topLeft, end: Alignment.bottomRight),
        ),
      );
}

void noop([_]) {}
void noop2(String a, String b) {}

Widget controlScene({DockEdge edge = DockEdge.bottom, CtlMenu? menu, bool touchpad = false, bool slides = false, bool collapsed = false}) => Stack(children: [
      const Positioned.fill(child: FakeVideo()),
      Positioned.fill(
        child: ControlDock(
          title: 'Кабинет 605',
          quality: '1280×720 · 30 к/с',
          onChangeHost: () {},
          edge: edge,
          touchpad: touchpad,
          menu: menu,
          slides: slides,
          collapsed: collapsed,
          onEdge: noop,
          onTouchpad: noop,
          onMenu: noop,
          onSlides: noop,
          onCollapsed: noop,
          onKey: noop,
          onCombo: noop,
          onText: noop2,
        ),
      ),
    ]);

final scenes = <String, Widget>{
  'hosts': HostsView(items: hosts, deviceIp: '192.168.0.157', onView: noop, onControl: noop, onAdd: noop, onRemove: noop),
  'hosts-many': HostsView(items: many, deviceIp: '192.168.0.157', onView: noop, onControl: noop, onAdd: noop, onRemove: noop),
  'hosts-empty': HostsView(items: const [], deviceIp: null, onView: noop, onControl: noop, onAdd: noop, onRemove: noop),
  'pair': PairView(found: const [Candidate('teacher-605', '192.168.0.108:8765'), Candidate('library-pc', '192.168.0.77:8766')], deviceIp: '192.168.0.157', onSubmit: noop2, onClose: noop),
  'pair-none': PairView(found: const [], deviceIp: '192.168.0.157', onSubmit: noop2, onClose: noop),
  'pair-error': PairView(
      found: const [Candidate('teacher-605', '192.168.0.108:8765')],
      error: 'Неверный код. Проверьте цифры на экране компьютера.',
      deviceIp: '192.168.0.157',
      onSubmit: noop2,
      onClose: noop),
  'pair-busy': PairView(found: const [], busy: true, deviceIp: '192.168.0.157', onSubmit: noop2, onClose: noop),
  'pair-sas': PairView(found: const [], busy: true, sas: '0427', onCancel: noop, deviceIp: '192.168.0.157', onSubmit: noop2, onClose: noop),
  'notice-revoked': NoticeView(
      title: 'Компьютер отключил эту доску',
      text: '«teacher-605» больше не принимает эту доску: привязка удалена на компьютере. Чтобы снова показывать его экран, добавьте компьютер заново.',
      button: 'К списку компьютеров',
      onClose: noop),
  'connecting': ConnectingView(name: 'teacher-605', addr: '192.168.0.108:8765', lost: false, status: 'Подготавливаем трансляцию', deviceIp: '192.168.0.157', onChange: noop),
  'lost': ConnectingView(
      name: 'teacher-605',
      addr: '192.168.0.108:8765',
      lost: true,
      status: 'Ожидаем ответа от компьютера',
      detail: 'Компьютер не ответил на поиск в сети, пробуем последний адрес',
      deviceIp: '192.168.0.157',
      onChange: noop),
  'message': MessageView(text: 'Урок окончен. Сдайте тетради на стол учителя.', onClose: noop),
  'message-long': MessageView(text: List.filled(12, 'Длинное объявление администратора о переносе занятий.').join(' '), onClose: noop),
  'overlay': Stack(children: [
    const Positioned.fill(child: FakeVideo()),
    Positioned(
      top: 0,
      left: 0,
      right: 0,
      child: StreamOverlay(
          visible: true,
          title: 'Кабинет 605 · teacher-605',
          stats: '1920×1080 · 25.0 к/с · пропущено 0/2 · декодер mediacodec',
          deviceIp: '192.168.0.157',
          onControl: () {},
          onChange: noop),
    ),
  ]),
  'control-bottom': controlScene(),
  'control-bottom-pad': controlScene(touchpad: true),
  'control-input': controlScene(menu: CtlMenu.input),
  'control-keys': controlScene(menu: CtlMenu.keys),
  'control-combos': controlScene(menu: CtlMenu.combos, touchpad: true),
  'control-text': controlScene(menu: CtlMenu.text),
  'control-left': controlScene(edge: DockEdge.left),
  'control-left-input': controlScene(edge: DockEdge.left, menu: CtlMenu.input),
  'control-right-keys': controlScene(edge: DockEdge.right, menu: CtlMenu.keys),
  'control-info': controlScene(menu: CtlMenu.info),
  'control-right-info': controlScene(edge: DockEdge.right, menu: CtlMenu.info),
  'control-slides': controlScene(slides: true),
  'control-collapsed': controlScene(collapsed: true),
  'control-collapsed-right': controlScene(edge: DockEdge.right, collapsed: true),
  'setup': Stack(children: [
    const Positioned.fill(child: FakeVideo()),
    Center(child: SetupDialog(initial: (control: false, install: false, sdk: 33), poll: () async => null, open: (_) async {})),
  ]),
  'setup-half': Center(child: SetupDialog(initial: (control: true, install: false, sdk: 30), poll: () async => null, open: (_) async {})),
  'toast': const Stack(children: [
    Positioned.fill(child: FakeVideo()),
    Positioned.fill(child: ToastPill(text: 'Компьютером уже управляет другая доска. Попробуйте позже.')),
  ]),
};

Future<void> save(WidgetTester t, String name, double dpr) async {
  await t.runAsync(() async {
    final ro = shot.currentContext!.findRenderObject()! as RenderRepaintBoundary;
    final img = await ro.toImage(pixelRatio: dpr);
    final png = await img.toByteData(format: ui.ImageByteFormat.png);
    final f = File('build/screens/$name.png')..createSync(recursive: true);
    f.writeAsBytesSync(png!.buffer.asUint8List());
  });
}

void main() {
  setUpAll(loadFonts);

  for (final MapEntry(key: sizeName, value: (size, dpr)) in sizes.entries) {
    for (final MapEntry(key: scene, value: w) in scenes.entries) {
      testWidgets('$scene $sizeName', (t) async {
        t.view.physicalSize = size * dpr;
        t.view.devicePixelRatio = dpr;
        addTearDown(t.view.reset);
        await t.pumpWidget(app(w));
        await t.pump();
        await t.pump(const Duration(milliseconds: 700)); // карточки доиграли появление
        await save(t, '${scene}_$sizeName', dpr);
      });
    }

    testWidgets('pair form validation $sizeName', (t) async {
      t.view.physicalSize = size * dpr;
      t.view.devicePixelRatio = dpr;
      addTearDown(t.view.reset);
      String? sent;
      await t.pumpWidget(app(PairView(found: const [], onSubmit: (a, c) => sent = '$a $c', onClose: noop)));
      await t.ensureVisible(find.text('Привязать'));
      await t.pump();
      await t.tap(find.text('Привязать'));
      await t.pump(const Duration(milliseconds: 300));
      expect(find.textContaining('IP-адрес'), findsWidgets);
      expect(find.textContaining('6 цифр кода'), findsOneWidget);
      expect(sent, isNull);
      await save(t, 'pair-invalid_$sizeName', dpr);
      await t.enterText(find.byType(TextField).first, '192.168.0.108');
      await t.enterText(find.byType(TextField).last, '12345678'); // лишнее обрезается до 6 цифр
      await t.ensureVisible(find.text('Привязать'));
      await t.pump();
      await t.tap(find.text('Привязать'));
      await t.pump();
      expect(sent, '192.168.0.108:8765 123456');
    });

    testWidgets('pair waiting shows SAS and cancel $sizeName', (t) async {
      t.view.physicalSize = size * dpr;
      t.view.devicePixelRatio = dpr;
      addTearDown(t.view.reset);
      var canceled = false;
      await t.pumpWidget(app(PairView(found: const [], busy: true, sas: '0427', onCancel: () => canceled = true, onSubmit: noop2, onClose: noop)));
      await t.pump();
      expect(find.text('0427'), findsOneWidget);
      expect(find.textContaining('должен совпадать'), findsOneWidget);
      await t.ensureVisible(find.text('Отмена'));
      await t.tap(find.text('Отмена'));
      expect(canceled, isTrue);
    });

    testWidgets('remove dialog $sizeName', (t) async {
      t.view.physicalSize = size * dpr;
      t.view.devicePixelRatio = dpr;
      addTearDown(t.view.reset);
      await t.pumpWidget(app(const SizedBox()));
      final r = confirmRemove(t.element(find.byType(SizedBox).last), 'teacher-605');
      await t.pump();
      await t.pump(const Duration(milliseconds: 500));
      await save(t, 'remove_$sizeName', dpr);
      await t.tap(find.text('Удалить').last);
      await t.pump();
      expect(await r, isTrue);
    });

    testWidgets('single show button $sizeName', (t) async {
      t.view.physicalSize = size * dpr;
      t.view.devicePixelRatio = dpr;
      addTearDown(t.view.reset);
      final taps = <String>[];
      await t.pumpWidget(app(HostsView(
        items: const [HostItem(id: 'x', name: 'teacher-212', addr: '192.168.0.31:8765', online: true, canControl: false)],
        onView: (h) => taps.add('view'),
        onControl: (h) => taps.add('control'),
        onAdd: noop,
        onRemove: noop,
      )));
      await t.pump(const Duration(milliseconds: 700));
      expect(find.text('Управление'), findsNothing); // выбора нет: управление включается само, если ПК разрешил
      await t.tap(find.text('Показать'));
      await t.pump();
      expect(taps, ['view']);
    });
  }
}
