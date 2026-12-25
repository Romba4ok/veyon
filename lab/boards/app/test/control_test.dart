// Управление ПК: координаты, жесты, пакеты событий, сеанс (lib/control.dart).
import 'dart:convert';
import 'dart:ui';

import 'package:board_viewer/control.dart';
import 'package:flutter_test/flutter_test.dart';

Future<void> wait(int ms) => Future.delayed(Duration(milliseconds: ms));

void main() {
  group('координаты', () {
    test('альбом: картинка 16:9 в экране 16:9 занимает всё', () {
      expect(videoRect(const Size(1920, 1080), 1920, 1080), const Rect.fromLTWH(0, 0, 1920, 1080));
      expect(toNorm(const Offset(960, 540), const Size(1920, 1080), 1920, 1080), const Offset(.5, .5));
    });

    test('альбом: 16:9 в экране 16:10 - поля сверху и снизу', () {
      const box = Size(1600, 1000);
      final r = videoRect(box, 1920, 1080); // ширина 1600, высота 900, поля по 50
      expect((r.left, r.top, r.width, r.height), (0, 50, 1600, 900));
      expect(toNorm(const Offset(800, 20), box, 1920, 1080), isNull); // чёрное поле
      expect(toNorm(const Offset(800, 980), box, 1920, 1080), isNull);
      expect(toNorm(const Offset(0, 50), box, 1920, 1080), const Offset(0, 0));
      expect(toNorm(const Offset(1600, 950), box, 1920, 1080), const Offset(1, 1));
      expect(toNorm(const Offset(400, 500), box, 1920, 1080), const Offset(.25, .5));
    });

    test('альбом: узкая картинка 4:3 в 16:9 - поля по бокам', () {
      const box = Size(1920, 1080);
      final r = videoRect(box, 1600, 1200); // 1440x1080, поля по 240
      expect((r.left, r.top, r.width, r.height), (240, 0, 1440, 1080));
      expect(toNorm(const Offset(100, 500), box, 1600, 1200), isNull);
      expect(toNorm(const Offset(240 + 720, 540), box, 1600, 1200), const Offset(.5, .5));
    });

    test('портрет: экран 800x1280, картинка 16:9 - большие поля сверху и снизу', () {
      const box = Size(800, 1280);
      final r = videoRect(box, 1920, 1080); // 800x450, поля по 415
      expect((r.left, r.top, r.width, r.height), (0, 415, 800, 450));
      expect(toNorm(const Offset(400, 100), box, 1920, 1080), isNull);
      expect(toNorm(const Offset(400, 640), box, 1920, 1080), const Offset(.5, .5));
      expect(toNorm(const Offset(200, 415 + 225), box, 1920, 1080), const Offset(.25, .5));
    });

    test('портрет: вертикальная картинка 9:16 заполняет портретный экран', () {
      const box = Size(720, 1280);
      expect(videoRect(box, 1080, 1920), const Rect.fromLTWH(0, 0, 720, 1280));
      expect(toNorm(const Offset(360, 320), box, 1080, 1920), const Offset(.5, .25));
    });

    test('размер видео неизвестен - касания не отправляются', () {
      expect(toNorm(const Offset(10, 10), const Size(800, 600), 0, 0), isNull);
      expect(videoRect(Size.zero, 1920, 1080), Rect.zero);
    });
  });

  group('жесты', () {
    late List<Ev> out;
    late TouchMapper m;
    setUp(() {
      out = [];
      m = TouchMapper(out.add)
        ..box = const Size(1600, 1000)
        ..vw = 1920
        ..vh = 1080; // картинка 1600x900, поля сверху и снизу по 50
    });

    test('тап - левый клик в точке касания', () {
      m.down(1, const Offset(800, 500), 0);
      m.up(1, const Offset(800, 500), 80);
      expect(out, [
        {'t': 'click', 'b': 'l', 'n': 1, 'x': .5, 'y': .5}
      ]);
    });

    test('тап на чёрном поле не отправляется', () {
      m.down(1, const Offset(800, 20), 0);
      m.up(1, const Offset(800, 20), 50);
      expect(out, isEmpty);
    });

    test('двойной тап: второй клик в той же точке (дрожание пальца убирается)', () {
      m.down(1, const Offset(400, 300), 0);
      m.up(1, const Offset(400, 300), 60);
      m.down(1, const Offset(410, 306), 200);
      m.up(1, const Offset(410, 306), 260);
      expect(out.length, 2);
      expect(out[1]['x'], out[0]['x']);
      expect(out[1]['y'], out[0]['y']);
      // третий тап - уже новый одиночный: клик в своей точке
      m.down(1, const Offset(410, 306), 300);
      m.up(1, const Offset(410, 306), 340);
      expect(out.length, 3);
      expect(out[2]['x'], isNot(out[0]['x']));
    });

    test('второй тап далеко или поздно - обычный клик в своей точке', () {
      m.down(1, const Offset(400, 300), 0);
      m.up(1, const Offset(400, 300), 60);
      m.down(1, const Offset(900, 300), 200);
      m.up(1, const Offset(900, 300), 260);
      expect(out[1]['x'], isNot(out[0]['x']));
    });

    test('долгое нажатие - правая кнопка, отпускание ничего не добавляет', () {
      m.down(1, const Offset(800, 500), 0);
      m.tick(400);
      expect(out, isEmpty);
      m.tick(520);
      m.up(1, const Offset(800, 500), 700);
      expect(out, [
        {'t': 'click', 'b': 'r', 'n': 1, 'x': .5, 'y': .5}
      ]);
    });

    test('перетаскивание: down в начале, move за пальцем, up в конце', () {
      m.down(1, const Offset(400, 300), 0);
      m.move(1, const Offset(405, 300), 20); // в пределах дрожания
      expect(out, isEmpty);
      m.move(1, const Offset(500, 300), 40);
      m.move(1, const Offset(800, 500), 60);
      m.up(1, const Offset(800, 500), 80);
      expect(out.map((e) => e['t']), ['down', 'move', 'move', 'up']);
      expect(out.first['x'], .25);
      expect(out.last, {'t': 'up', 'b': 'l', 'x': .5, 'y': .5});
    });

    test('перетаскивание за картинку: движения вне картинки не шлются, up в последней точке внутри', () {
      m.down(1, const Offset(800, 500), 0);
      m.move(1, const Offset(900, 500), 20);
      m.move(1, const Offset(900, 10), 40); // ушли на чёрное поле
      m.up(1, const Offset(900, 10), 60);
      expect(out.map((e) => e['t']), ['down', 'move', 'up']);
      expect(out.last['y'], .5);
    });

    test('прокрутка двумя пальцами: колесо идёт за пальцами, сначала курсор под пальцы', () {
      m.down(1, const Offset(700, 500), 0);
      m.down(2, const Offset(900, 500), 10);
      m.move(1, const Offset(700, 540), 30);
      m.move(2, const Offset(900, 540), 30); // оба палец вниз на 40 px
      m.move(1, const Offset(700, 600), 50);
      m.move(2, const Offset(900, 600), 50);
      expect(out.first['t'], 'move');
      final dy = out.where((e) => e['t'] == 'scroll').fold<int>(0, (a, e) => a + (e['dy'] as int));
      expect(dy, greaterThan(100)); // палец вниз - колесо в плюс (содержимое едет вниз)
      m.up(1, const Offset(700, 600), 70);
      m.up(2, const Offset(900, 600), 70);
      expect(out.where((e) => e['t'] == 'click'), isEmpty); // это была прокрутка, а не тап
    });

    test('прокрутка влево-вправо: палец вправо - колесо в минус', () {
      m.down(1, const Offset(700, 500), 0);
      m.down(2, const Offset(900, 500), 10);
      for (var i = 1; i <= 5; i++) {
        m.move(1, Offset(700.0 + i * 20, 500), 20 + i);
        m.move(2, Offset(900.0 + i * 20, 500), 20 + i);
      }
      final dx = out.where((e) => e['t'] == 'scroll').fold<int>(0, (a, e) => a + (e['dx'] as int));
      expect(dx, lessThan(0));
    });

    test('тап двумя пальцами - правая кнопка в центре между ними', () {
      m.down(1, const Offset(700, 500), 0);
      m.down(2, const Offset(900, 500), 10);
      m.up(1, const Offset(700, 500), 90);
      m.up(2, const Offset(900, 500), 95);
      expect(out, [
        {'t': 'click', 'b': 'r', 'n': 1, 'x': .5, 'y': .5}
      ]);
    });

    test('второй палец во время перетаскивания отпускает кнопку', () {
      m.down(1, const Offset(400, 300), 0);
      m.move(1, const Offset(500, 300), 20);
      m.down(2, const Offset(900, 500), 30);
      expect(out.last['t'], 'up');
      m.up(1, const Offset(500, 300), 40);
      m.up(2, const Offset(900, 500), 40);
      expect(out.where((e) => e['t'] == 'up').length, 1);
    });

    test('cancel отпускает зажатую кнопку', () {
      m.down(1, const Offset(400, 300), 0);
      m.move(1, const Offset(500, 300), 20);
      out.clear();
      m.cancel();
      expect(out.single['t'], 'up');
      m.cancel();
      expect(out.length, 1);
    });

    test('тачпад: вход ставит курсор в центр, палец двигает его относительно', () {
      m.mode = PadMode.touchpad;
      expect(out.single, {'t': 'move', 'x': .5, 'y': .5});
      out.clear();
      m.down(1, const Offset(100, 100), 0);
      m.move(1, const Offset(260, 100), 20); // 160 px вправо = 0.1 ширины картинки * 1.6
      final x = out.last['x'] as double;
      expect(x, closeTo(.5 + 160 / 1600 * TouchMapper.padGain, 1e-4));
      expect(out.last['y'], .5);
      m.up(1, const Offset(260, 100), 40);
      expect(out.last['t'], 'move'); // кнопка не нажималась
    });

    test('тачпад: тап - клик в положении курсора, курсор не прыгает на палец', () {
      m.mode = PadMode.touchpad;
      out.clear();
      m.down(1, const Offset(100, 100), 0);
      m.up(1, const Offset(100, 100), 60);
      expect(out.single, {'t': 'click', 'b': 'l', 'n': 1, 'x': .5, 'y': .5});
    });

    test('тачпад: тап и сразу палец с движением - перетаскивание', () {
      m.mode = PadMode.touchpad;
      out.clear();
      m.down(1, const Offset(100, 100), 0);
      m.up(1, const Offset(100, 100), 60);
      m.down(1, const Offset(100, 100), 200);
      m.move(1, const Offset(200, 100), 220);
      m.up(1, const Offset(200, 100), 260);
      expect(out.map((e) => e['t']), ['click', 'down', 'move', 'up']);
    });

    test('тачпад: курсор не выходит за картинку', () {
      m.mode = PadMode.touchpad;
      m.down(1, const Offset(100, 100), 0);
      for (var i = 1; i <= 20; i++) {
        m.move(1, Offset(100.0 + i * 100, 100), i);
      }
      expect(out.last['x'], 1.0);
    });

    test('тачпад: два пальца - прокрутка без перемещения курсора, тап двумя - правый клик в курсоре', () {
      m.mode = PadMode.touchpad;
      out.clear();
      m.down(1, const Offset(700, 500), 0);
      m.down(2, const Offset(900, 500), 10);
      m.up(1, const Offset(700, 500), 80);
      m.up(2, const Offset(900, 500), 85);
      expect(out.single, {'t': 'click', 'b': 'r', 'n': 1, 'x': .5, 'y': .5});
    });

    test('смена режима отпускает зажатое и не теряет курсор', () {
      m.down(1, const Offset(400, 300), 0);
      m.move(1, const Offset(800, 500), 20);
      m.mode = PadMode.touchpad;
      expect(out.last['t'], 'up');
      expect(m.cursor, const Offset(.5, .5));
    });
  });

  group('клавиатура', () {
    test('keyEvents и combo', () {
      expect(keyEvents('ESC'), [
        {'t': 'key', 'vk': 'ESC', 'down': true},
        {'t': 'key', 'vk': 'ESC', 'down': false},
      ]);
      expect(combo(['CTRL', 'S']), {'t': 'combo', 'keys': ['CTRL', 'S']});
    });

    test('textEvents: дописано, стёрто, заменено', () {
      expect(textEvents('при', 'привет'), [
        {'t': 'text', 's': 'вет'}
      ]);
      expect(textEvents('привет', 'приве').map((e) => e['vk']), ['BACK', 'BACK']);
      final r = textEvents('привет', 'приказ'); // стёрли «вет», дописали «каз»
      expect(r.where((e) => e['t'] == 'key').length, 2 * 3);
      expect(r.last, {'t': 'text', 's': 'каз'});
      expect(textEvents('abc', 'abc'), isEmpty);
    });

    test('textEvents: длинный текст режется по 200, суррогатная пара не рвётся', () {
      final r = textEvents('', 'a' * 450);
      expect(r.map((e) => (e['s'] as String).length), [200, 200, 50]);
      final emoji = '😀' * 150; // 300 единиц UTF-16
      for (final e in textEvents('', emoji)) {
        final s = e['s'] as String;
        expect(s.length, lessThanOrEqualTo(200));
        expect(s.runes.length * 2, s.length); // каждая пара целая
      }
      expect(textEvents('😀', '').length, 2); // один символ-пара = один Backspace
    });
  });

  group('пакеты', () {
    test('подряд идущие move сливаются, scroll суммируется, hb не дублируется', () {
      final b = EventBatch()
        ..add({'t': 'move', 'x': .1, 'y': .1})
        ..add({'t': 'move', 'x': .2, 'y': .2})
        ..add({'t': 'scroll', 'dy': 24, 'dx': 0})
        ..add({'t': 'scroll', 'dy': 30, 'dx': -24})
        ..add({'t': 'hb'})
        ..add({'t': 'hb'})
        ..add({'t': 'click', 'b': 'l', 'n': 1, 'x': .2, 'y': .2});
      expect(b.take(), [
        {'t': 'move', 'x': .2, 'y': .2},
        {'t': 'scroll', 'dy': 54, 'dx': -24},
        {'t': 'hb'},
        {'t': 'click', 'b': 'l', 'n': 1, 'x': .2, 'y': .2},
      ]);
      expect(b.isEmpty, isTrue);
    });

    test('move между кликами не сливается с ними; take(max) отдаёт по частям', () {
      final b = EventBatch()
        ..add({'t': 'down', 'b': 'l', 'x': 0.0, 'y': 0.0})
        ..add({'t': 'move', 'x': .1, 'y': 0.0})
        ..add({'t': 'up', 'b': 'l', 'x': .1, 'y': 0.0});
      expect(b.length, 3);
      expect(b.take(2).length, 2);
      expect(b.take().length, 1);
    });
  });

  group('ошибки', () {
    Map<String, dynamic> r(int st, [String body = '']) => {'status': st, 'body': body};
    test('успех', () => expect(ctlFailure(r(200, '{"ok":true}')), isNull));
    test('занято, нет права, отзыв, сеть, блокировка, срок', () {
      expect(ctlFailure(r(409, 'busy'))!.code, 'busy');
      expect(ctlFailure(r(409, 'busy'))!.text, contains('другая доска'));
      expect(ctlFailure(r(409, 'no session'))!.code, 'lost');
      expect(ctlFailure(r(403, 'no permission: control'))!.code, 'perm');
      expect(ctlFailure(r(403, 'no permission: control'))!.text, contains('Управление'));
      expect(ctlFailure({'status': 403, 'body': 'revoked', 'revoked': true})!.code, 'revoked');
      expect(ctlFailure(r(0))!.code, 'net');
      expect(ctlFailure(r(403, 'blocked'))!.code, 'blocked');
      expect(ctlFailure(r(403, 'expired'))!.code, 'expired');
      expect(ctlFailure(r(403, 'bad sig'))!.code, 'sig');
      expect(ctlFailure(r(501, 'control unavailable'))!.code, 'unavail');
      expect(ctlFailure(r(400, 'bad source'))!.code, 'source');
      expect(ctlFailure(r(429))!.code, 'limit');
      expect(ctlFailure(r(500))!.code, 'other');
    });
  });

  group('сеанс', () {
    late List<({String path, Map body})> calls;
    late Map<String, dynamic> Function(String path, int n) reply;
    Future<Map<String, dynamic>> send(String id, String method, String path, {Map<String, String> params = const {}, String? bodyJson}) async {
      calls.add((path: path, body: jsonDecode(bodyJson ?? '{}') as Map));
      return reply(path, calls.where((c) => c.path == path).length);
    }

    setUp(() {
      calls = [];
      reply = (_, _) => {'status': 200, 'body': '{"ok":true}'};
    });

    ControlSession make({void Function(CtlFailure)? onEnd, int hb = 30}) =>
        ControlSession('h1', send: send, onEnd: onEnd, flushEvery: const Duration(milliseconds: 5), hbEvery: Duration(milliseconds: hb));

    test('open: тело содержит сеанс; 409 busy - отказ без таймеров', () async {
      reply = (_, _) => {'status': 409, 'body': 'busy'};
      final s = make();
      final f = await s.open();
      expect(f!.code, 'busy');
      expect(s.isOpen, isFalse);
      expect(calls.single.path, '/ctl/open');
      expect(calls.single.body['session'], s.id);
      s.add({'t': 'hb'});
      await wait(30);
      expect(calls.length, 1); // ничего не уходит
    });

    test('open: размер области с ПК запоминается; без него (старый ПК) его нет', () async {
      reply = (_, _) => {'status': 200, 'body': '{"ok":true,"session":"x","source":{"w":1920,"h":1080}}'};
      final s = make();
      expect(await s.open(), isNull);
      expect(s.source, (1920, 1080));
      await s.close();
      final old = make();
      reply = (_, _) => {'status': 200, 'body': '{"ok":true}'};
      expect(await old.open(), isNull);
      expect(old.source, isNull);
      await old.close();
    });

    test('события уходят пачкой, за один запрос; hb идёт сам', () async {
      final s = make();
      expect(await s.open(), isNull);
      s.add({'t': 'move', 'x': .1, 'y': .1});
      s.add({'t': 'move', 'x': .2, 'y': .2});
      s.add({'t': 'click', 'b': 'l', 'n': 1, 'x': .2, 'y': .2});
      await wait(25);
      final ev = calls.where((c) => c.path == '/ctl/events').toList();
      expect(ev.length, 1);
      expect(ev.first.body['session'], s.id);
      expect((ev.first.body['events'] as List).map((e) => e['t']), ['move', 'click']);
      await wait(80);
      expect(calls.where((c) => c.path == '/ctl/events').length, greaterThan(1)); // hb
      expect(calls.where((c) => c.path == '/ctl/events').skip(1).first.body['events'], [
        {'t': 'hb'}
      ]);
      await s.close();
    });

    test('close: остаток событий и /ctl/close, после этого тишина', () async {
      final s = make();
      await s.open();
      s.add({'t': 'up', 'b': 'l', 'x': .5, 'y': .5});
      await s.close();
      expect(calls.map((c) => c.path).toList().sublist(calls.length - 2), ['/ctl/events', '/ctl/close']);
      final n = calls.length;
      s.add({'t': 'hb'});
      await wait(40);
      expect(calls.length, n);
      await s.close(); // повторный close безвреден
      expect(calls.length, n);
    });

    test('ПК закрыл сеанс (409) - onEnd один раз', () async {
      final ended = <CtlFailure>[];
      final s = make(onEnd: ended.add);
      await s.open();
      reply = (p, _) => p == '/ctl/events' ? {'status': 409, 'body': 'no session'} : {'status': 200, 'body': ''};
      s.add({'t': 'hb'});
      await wait(30);
      s.add({'t': 'hb'});
      await wait(30);
      expect(ended.single.code, 'lost');
      expect(s.isOpen, isFalse);
    });

    test('пропадание сети терпится два запроса подряд, на третьем сеанс заканчивается', () async {
      final ended = <CtlFailure>[];
      final s = make(onEnd: ended.add, hb: 100000); // hb не мешает счёту
      await s.open();
      reply = (p, _) => p == '/ctl/events' ? {'status': 0, 'body': ''} : {'status': 200, 'body': ''};
      for (var i = 0; i < 3; i++) {
        s.add({'t': 'click', 'b': 'l', 'n': 1, 'x': i / 10, 'y': 0.0});
        await wait(20);
        expect(ended.length, i < 2 ? 0 : 1);
      }
      expect(ended.single.code, 'net');
    });
  });
}
