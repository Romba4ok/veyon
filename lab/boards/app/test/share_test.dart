// Раздел «Файлы»: модель передачи, тексты, история (lib/share.dart).
import 'package:board_viewer/host.dart';
import 'package:board_viewer/share.dart';
import 'package:flutter_test/flutter_test.dart';

Transfer tr(String id, {String status = 'done', int size = 1000, int sent = 0, String error = '', String dir = 'out', String phase = ''}) => Transfer.fromMap({
      'id': id, 'dir': dir, 'host_id': 'h1', 'host': 'teacher-605', 'name': '$id.pdf', 'size': size, 'sent': sent, 'status': status, 'phase': phase, 'error': error, 'time': 0, 'path': 'p',
    });

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();

  test('Transfer.fromMap: направление, статусы, прогресс', () {
    final t = tr('a', status: 'sending', size: 200, sent: 50, phase: 'send');
    expect((t.incoming, t.active, t.progress), (false, true, .25));
    expect(tr('b', status: 'sending', size: 200, phase: 'hash').progress, isNull); // считаем сумму: прогресса ещё нет
    expect(tr('c', dir: 'in').incoming, isTrue);
    expect(tr('d', status: 'error').failed, isTrue);
    expect(tr('e', status: 'queued').active, isTrue);
    expect(Transfer.fromMap({'id': 'x'}).size, -1);
  });

  test('formatSize', () {
    expect(formatSize(-1), '');
    expect(formatSize(820), '820 Б');
    expect(formatSize(1024), '1,0 КБ');
    expect(formatSize(1536 * 1024), '1,5 МБ');
    expect(formatSize(250 * 1024 * 1024), '250 МБ');
    expect(formatSize(3 * 1024 * 1024 * 1024), '3,0 ГБ');
  });

  test('shareError: у каждого кода понятный текст, 413/507/422 - свои', () {
    for (final c in ['net', 'too_large', 'no_space', 'bad_sha', 'perm', 'blocked', 'expired', 'revoked', 'sig', 'limit', 'gone', 'changed', 'interrupted', 'other', '']) {
      expect(shareError(c), isNotEmpty);
    }
    expect(shareError('too_large'), contains('больше'));
    expect(shareError('no_space'), contains('места'));
    expect(shareError('bad_sha'), contains('контрольная сумма'));
    expect(shareError('perm'), contains('право'));
  });

  test('transferStatus', () {
    expect(transferStatus(tr('a', status: 'queued')), 'В очереди');
    expect(transferStatus(tr('a', status: 'sending', size: 2048, sent: 1024, phase: 'send')), '1,0 КБ из 2,0 КБ');
    expect(transferStatus(tr('a', status: 'sending', phase: 'hash')), contains('Готовим'));
    expect(transferStatus(tr('a')), startsWith('Отправлен'));
    expect(transferStatus(tr('a', dir: 'in')), startsWith('Получен'));
    expect(transferStatus(tr('a', status: 'canceled')), 'Отменено');
    expect(transferStatus(tr('a', status: 'error', error: 'no_space')), contains('места'));
  });

  test('mergeTransfer: новая сверху, существующая заменяется на месте', () {
    var l = <Transfer>[];
    l = mergeTransfer(l, tr('a', status: 'queued'));
    l = mergeTransfer(l, tr('b', status: 'queued'));
    expect(l.map((t) => t.id), ['b', 'a']);
    l = mergeTransfer(l, tr('a', status: 'done'));
    expect(l.map((t) => '${t.id}:${t.status}'), ['b:queued', 'a:done']);
  });

  test('formatWhen: сегодня и раньше', () {
    final now = DateTime(2026, 12, 2, 15, 0);
    expect(formatWhen(DateTime(2026, 12, 2, 9, 5).millisecondsSinceEpoch, now), 'сегодня 09:05');
    expect(formatWhen(DateTime(2026, 12, 1, 23, 59).millisecondsSinceEpoch, now), '01.12 23:59');
  });

  test('canSendFiles: только с правом files_put', () {
    HostBinding b(List<String> p) => HostBinding(id: 'a', name: 'n', addr: '', perms: p, syncedAt: 0);
    expect(canSendFiles(b(['view', 'files_put'])), isTrue);
    expect(canSendFiles(b(['view', 'files_get'])), isFalse);
  });

  test('ShareApi: вызовы канала и разбор списка', () async {
    final calls = <String>[];
    TestDefaultBinaryMessengerBinding.instance.defaultBinaryMessenger.setMockMethodCallHandler(hostChannel, (c) async {
      calls.add('${c.method} ${c.arguments}');
      return switch (c.method) {
        'shareList' => [
            {'id': 'out-1', 'dir': 'out', 'host_id': 'h1', 'host': 'pc', 'name': 'a.pdf', 'size': 10, 'sent': 10, 'status': 'done', 'time': 1, 'path': 'content://x'}
          ],
        'pickFiles' => true,
        'shareRetry' => true,
        'shareOpen' => 'noapp',
        _ => null,
      };
    });
    addTearDown(() => TestDefaultBinaryMessengerBinding.instance.defaultBinaryMessenger.setMockMethodCallHandler(hostChannel, null));
    expect((await ShareApi.list()).single.name, 'a.pdf');
    expect(await ShareApi.pick('h1'), isTrue);
    expect(await ShareApi.retry('out-1'), isTrue);
    expect(await ShareApi.open('out-1'), 'noapp');
    expect(openError('noapp'), contains('приложения'));
    await ShareApi.throttle(true);
    expect(calls, contains('pickFiles {host_id: h1}'));
    expect(calls, contains('shareThrottle {on: true}'));
  });
}
