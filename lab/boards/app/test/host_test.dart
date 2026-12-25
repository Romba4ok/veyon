// Данные привязок и разбор ответов ПК (lib/host.dart): discovery v2, тексты ошибок, обмен с Kotlin через MethodChannel.
import 'package:board_viewer/control.dart';
import 'package:board_viewer/host.dart';
import 'package:flutter/services.dart';
import 'package:flutter_test/flutter_test.dart';

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();

  test('parseHostReply: CSHOST2, имя с двоеточием, флаг окна сопряжения, чужие ответы', () {
    final h = parseHostReply('CSHOST2:8766:0123456789abcdef:p:Каб: 605', '192.168.0.5')!;
    expect((h.hostId, h.name, h.addr, h.pairing), ('0123456789abcdef', 'Каб: 605', '192.168.0.5:8766', true));
    expect(parseHostReply('CSHOST2:8765:abc::PC', '10.0.0.1')!.pairing, isFalse);
    expect(parseHostReply('CSHOST2:8765:abc::', '10.0.0.1')!.name, '10.0.0.1'); // пустое имя -> IP
    expect(parseHostReply('SCREENCAST:8765:PC', '10.0.0.1'), isNull); // старый ответ без host_id не годится
    expect(parseHostReply('CSHOST2:x:abc::PC', '10.0.0.1'), isNull);
    expect(parseHostReply('CSHOST2:8765::p:PC', '10.0.0.1'), isNull);
    expect(parseHostReply('CSHOST2:70000:abc::PC', '10.0.0.1'), isNull);
  });

  test('catchUpSpeed: лишний запас догоняется, малый - обычная скорость, между порогами не меняется', () {
    expect(catchUpSpeed(null, 1.15), 1);
    expect(catchUpSpeed(1.4, 1), 1.15);
    expect(catchUpSpeed(0.3, 1.15), 1.15);
    expect(catchUpSpeed(0.3, 1), 1);
    expect(catchUpSpeed(0.05, 1.15), 1);
  });

  test('pairError и denyNotice: у каждого кода понятный текст', () {
    for (final c in ['addr', 'code', 'net', 'off', 'limit', 'bad_code', 'denied', 'timeout', 'tag', 'proto', null]) {
      expect(pairError(c), isNotEmpty);
    }
    expect(pairError('bad_code'), contains('Неверный код'));
    expect(denyNotice('proto').$1, 'Обновите приложение');
    expect(denyNotice('blocked').$1, contains('заблокирована'));
    expect(denyNotice('expired').$1, contains('Срок'));
    expect(denyNotice('no permission: view').$1, contains('права'));
    expect(denyNotice('bad sig').$2, contains('bad sig'));
  });

  test('неподтверждённый ПК: info, streamUrl и request дают unverified, интерфейс объясняет', () async {
    TestDefaultBinaryMessengerBinding.instance.defaultBinaryMessenger.setMockMethodCallHandler(hostChannel, (c) async {
      switch (c.method) {
        case 'info':
          return {'error': 'unverified'};
        case 'streamUrl':
          return {'error': 'unverified'};
        case 'request':
          return {'status': 0, 'body': 'unverified', 'unverified': true};
      }
      return null;
    });
    addTearDown(() => TestDefaultBinaryMessengerBinding.instance.defaultBinaryMessenger.setMockMethodCallHandler(hostChannel, null));

    expect((await HostApi.info('h1'))['error'], 'unverified');
    await expectLater(HostApi.streamUrl('h1'), throwsA(isA<HostError>().having((e) => e.code, 'code', 'unverified')));
    final f = ctlFailure(await HostApi.request('h1', 'POST', '/ctl/open', bodyJson: '{}'));
    expect(f?.code, 'unverified');
    expect(f?.text, contains('Возможна подмена'));
    expect(denyNotice('unverified').$2, contains('обратитесь к администратору'));
  });

  test('HostApi: вызовы канала и разбор ответов', () async {
    final calls = <MethodCall>[];
    TestDefaultBinaryMessengerBinding.instance.defaultBinaryMessenger.setMockMethodCallHandler(hostChannel, (c) async {
      calls.add(c);
      switch (c.method) {
        case 'hosts':
          return [
            {'host_id': 'h1', 'name': 'teacher-605', 'addr': '10.0.0.2:8765', 'perms': ['view', 'control', 'autoconnect'], 'synced_at': 5},
            {'host_id': 'h2', 'name': 'pc', 'addr': '', 'perms': <String>[], 'synced_at': 0},
          ];
        case 'pair':
          return c.arguments['code'] == '123456' ? {'ok': true, 'host_id': 'h1', 'name': 'teacher-605'} : {'ok': false, 'error': 'bad_code'};
        case 'streamUrl':
          return {'url': 'http://10.0.0.2:8765/stream?d=x&n=1&s=y'};
        case 'info':
          return {'error': 'revoked'};
        case 'setAddr':
          return true;
        default:
          return null;
      }
    });
    addTearDown(() => TestDefaultBinaryMessengerBinding.instance.defaultBinaryMessenger.setMockMethodCallHandler(hostChannel, null));

    final l = await HostApi.hosts();
    expect(l.length, 2);
    expect((l[0].canControl, l[0].autoconnect, l[0].canView), (true, true, true));
    expect((l[1].canControl, l[1].canView), (false, false));
    final ok = await HostApi.pair('10.0.0.2:8765', '123456');
    expect((ok.ok, ok.hostId), (true, 'h1'));
    final bad = await HostApi.pair('10.0.0.2:8765', '000000');
    expect((bad.ok, bad.error), (false, 'bad_code'));
    await HostApi.cancelPair();
    expect(calls.last.method, 'cancelPair');
    expect(await HostApi.streamUrl('h1'), startsWith('http://10.0.0.2:8765/stream?'));
    expect((await HostApi.info('h1'))['error'], 'revoked');
    expect(await HostApi.setAddr('h1', '10.0.0.3:8765'), isTrue);
    await HostApi.request('h1', 'POST', '/ctl/open', params: {'session': 's'}, bodyJson: '{}');
    final r = calls.last;
    expect(r.method, 'request');
    expect(r.arguments, {'host_id': 'h1', 'method': 'POST', 'path': '/ctl/open', 'params': {'session': 's'}, 'body': '{}'});
  });
}
