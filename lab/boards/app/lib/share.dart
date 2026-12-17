// Раздел «Файлы»: передачи доска <-> ПК. Выбор файла, отправка и история живут в Kotlin (Share.kt); здесь модель, тексты и вызовы канала.
import 'host.dart';

/// Одна передача из истории. dir: out - с доски на ПК, in - с ПК на доску. status: queued, sending, done, error, canceled.
class Transfer {
  const Transfer({
    required this.id,
    required this.incoming,
    required this.hostId,
    required this.host,
    required this.name,
    required this.size,
    required this.sent,
    required this.status,
    required this.hashing,
    required this.error,
    required this.time,
    required this.path,
  });
  final String id, hostId, host, name, status, error, path;
  final bool incoming, hashing; // hashing - считаем контрольную сумму перед отправкой
  final int size, sent, time; // time - миллисекунды Unix

  bool get active => status == 'queued' || status == 'sending';
  bool get done => status == 'done';
  bool get failed => status == 'error';
  double? get progress => status == 'sending' && !hashing && size > 0 ? (sent / size).clamp(0.0, 1.0) : null;

  factory Transfer.fromMap(Map m) => Transfer(
        id: '${m['id']}',
        incoming: m['dir'] == 'in',
        hostId: '${m['host_id'] ?? ''}',
        host: '${m['host'] ?? ''}',
        name: '${m['name'] ?? ''}',
        size: (m['size'] as num?)?.toInt() ?? -1,
        sent: (m['sent'] as num?)?.toInt() ?? 0,
        status: '${m['status'] ?? ''}',
        hashing: m['phase'] == 'hash',
        error: '${m['error'] ?? ''}',
        time: (m['time'] as num?)?.toInt() ?? 0,
        path: '${m['path'] ?? ''}',
      );
}

/// Размер для людей: «1,4 МБ», «820 Б»; неизвестный (< 0) - пустая строка.
String formatSize(int b) {
  if (b < 0) return '';
  if (b < 1024) return '$b Б';
  const u = ['КБ', 'МБ', 'ГБ'];
  var v = b / 1024.0;
  var i = 0;
  while (v >= 1024 && i < u.length - 1) {
    v /= 1024;
    i++;
  }
  return '${v >= 100 ? v.toStringAsFixed(0) : v.toStringAsFixed(1).replaceAll('.', ',')} ${u[i]}';
}

/// Понятный текст ошибки отправки по коду из Share.kt / ShareLogic.errorCode.
String shareError(String code) => switch (code) {
      'net' => 'Нет связи с компьютером. Проверьте сеть и повторите.',
      'too_large' => 'Файл больше, чем компьютер готов принять.',
      'no_space' => 'На компьютере не хватает места для этого файла.',
      'bad_sha' => 'Файл дошёл с ошибкой (контрольная сумма не совпала). Повторите отправку.',
      'perm' => 'Компьютер не разрешает этой доске отправлять файлы. Включите для этой доски право отправки файлов в окне CaspianScreen на компьютере.',
      'blocked' => 'Доска заблокирована администратором компьютера.',
      'expired' => 'Срок доступа этой доски к компьютеру истёк.',
      'revoked' => 'Компьютер удалил привязку этой доски. Добавьте компьютер заново.',
      'unverified' => 'ПК не подтвердил подлинность. Возможна подмена, обратитесь к администратору.',
      'sig' => 'Компьютер не принял запрос. Проверьте, что время на доске и компьютере совпадает.',
      'limit' => 'Слишком много запросов к компьютеру. Подождите немного и повторите.',
      'gone' => 'Файл недоступен: его удалили или переместили. Выберите файл заново.',
      'changed' => 'Файл изменился во время отправки. Повторите.',
      'interrupted' => 'Приложение закрылось посреди передачи. Повторите.',
      _ => 'Не удалось отправить файл. Повторите позже.',
    };

/// Строка состояния под именем файла.
String transferStatus(Transfer t) {
  final size = formatSize(t.size);
  return switch (t.status) {
    'queued' => 'В очереди',
    'sending' => t.hashing ? 'Готовим файл…' : '${formatSize(t.sent)} из $size',
    'done' => t.incoming ? 'Получен · $size' : 'Отправлен · $size',
    'canceled' => 'Отменено',
    _ => shareError(t.error),
  };
}

/// Время передачи для списка: «сегодня 14:05» или «01.12 14:05».
String formatWhen(int ms, DateTime now) {
  final t = DateTime.fromMillisecondsSinceEpoch(ms);
  String p(int v) => v.toString().padLeft(2, '0');
  final hm = '${p(t.hour)}:${p(t.minute)}';
  return t.year == now.year && t.month == now.month && t.day == now.day ? 'сегодня $hm' : '${p(t.day)}.${p(t.month)} $hm';
}

/// Какие ПК годятся для отправки: у привязки есть право files_put.
bool canSendFiles(HostBinding h) => h.perms.contains('files_put');

abstract final class ShareApi {
  static Future<List<Transfer>> list() async {
    try {
      final l = await hostChannel.invokeMethod<List>('shareList') ?? const [];
      return [for (final m in l) Transfer.fromMap(m as Map)];
    } catch (_) {
      return const [];
    }
  }

  /// Открывает системное окно выбора файлов; выбранное уходит на ПК. false - окна выбора на этом устройстве нет.
  static Future<bool> pick(String hostId) async {
    try {
      return await hostChannel.invokeMethod<bool>('pickFiles', {'host_id': hostId}) ?? false;
    } catch (_) {
      return false;
    }
  }

  static Future<void> cancel(String id) => hostChannel.invokeMethod('shareCancel', {'id': id});
  static Future<bool> retry(String id) async => await hostChannel.invokeMethod<bool>('shareRetry', {'id': id}) ?? false;
  static Future<void> delete(String id) => hostChannel.invokeMethod('shareDelete', {'id': id});
  static Future<void> clear() => hostChannel.invokeMethod('shareClear');

  /// null - открыто; иначе gone (файла нет) или noapp (нет приложения для такого файла).
  static Future<String?> open(String id) async {
    try {
      return await hostChannel.invokeMethod<String>('shareOpen', {'id': id});
    } catch (_) {
      return 'gone';
    }
  }

  /// Идёт показ экрана: передача файлов замедляется, чтобы не рвать картинку.
  static Future<void> throttle(bool on) async {
    try {
      await hostChannel.invokeMethod('shareThrottle', {'on': on});
    } catch (_) {}
  }
}

/// Обновляет список передач по событию shareChanged: запись заменяется по id или добавляется сверху.
List<Transfer> mergeTransfer(List<Transfer> l, Transfer t) {
  final i = l.indexWhere((x) => x.id == t.id);
  return i < 0 ? [t, ...l] : [...l.sublist(0, i), t, ...l.sublist(i + 1)];
}

String openError(String code) => code == 'noapp' ? 'На этой доске нет приложения, которое открывает такие файлы.' : 'Файл не найден: его удалили или переместили.';
