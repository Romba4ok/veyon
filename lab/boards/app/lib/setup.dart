// Окно «Настройка доски»: разрешения, без которых не работают экран доски на ПК и обновление с ПК.
// Показывается при запуске, пока что-то не включено; каждый шаг открывает ровно тот экран настроек, где переключатель.
// Состояние спрашивается у Android раз в секунду: вернулись из настроек - галочка уже стоит.
import 'dart:async';

import 'package:flutter/material.dart';

import 'host.dart';
import 'package:shared_preferences/shared_preferences.dart';
import 'package:flutter/services.dart';

import 'ui.dart';

typedef SetupStatus = ({bool control, bool install, int sdk});

abstract final class BoardSetup {
  static const _ch = MethodChannel('caspian/setup');

  static Future<SetupStatus?> status() async {
    try {
      final m = await _ch.invokeMapMethod<String, dynamic>('status');
      if (m == null) return null;
      return (control: m['control'] == true, install: m['install'] == true, sdk: (m['sdk'] as num?)?.toInt() ?? 0);
    } catch (_) {
      return null; // старая сборка или не Android
    }
  }

  static Future<void> open(String what) async {
    try {
      await _ch.invokeMethod('open', {'what': what});
    } catch (_) {}
  }

  /// Загруженные открытые ключи Veyon: [{name, fp}].
  static Future<List<({String name, String fp})>> keys() async {
    try {
      final l = await _ch.invokeListMethod<Map>('keys') ?? const [];
      return [for (final m in l) (name: '${m['name']}', fp: '${m['fp']}')];
    } catch (_) {
      return const [];
    }
  }

  /// Выбор файла ключа. null - ключ добавлен, иначе код: cancel, private, bad, read, picker, busy.
  static Future<String?> pickKey() async {
    try {
      return await _ch.invokeMethod<String>('pickKey');
    } catch (_) {
      return 'picker';
    }
  }

  static Future<void> removeKey(String fp) async {
    try {
      await _ch.invokeMethod('removeKey', {'fp': fp});
    } catch (_) {}
  }
}

/// Понятный текст ошибки выбора ключа.
String keyError(String code) => switch (code) {
      'private' => 'Это закрытый ключ. На доску нужен открытый: папка keys\\public на компьютере администратора.',
      'bad' => 'В файле нет открытого ключа Veyon. Нужен файл key из C:\\ProgramData\\Veyon\\keys\\public\\<имя ключа>.',
      'read' => 'Файл не прочитался. Попробуйте ещё раз или скопируйте его на доску.',
      'picker' => 'На этой доске не открылся выбор файла.',
      _ => '',
    };

/// Окно «Ключ администратора»: открытый ключ Veyon (тот же, что на ПК учеников). Компьютер с парным закрытым
/// ключом сам привязывает доску, если она заведена в Veyon Configurator, - код вводить не нужно.
class KeyDialog extends StatefulWidget {
  const KeyDialog({super.key, this.load = BoardSetup.keys, this.pick = BoardSetup.pickKey, this.remove = BoardSetup.removeKey});
  final Future<List<({String name, String fp})>> Function() load;
  final Future<String?> Function() pick;
  final Future<void> Function(String fp) remove;
  @override
  State<KeyDialog> createState() => _KeyDialogState();
}

class _KeyDialogState extends State<KeyDialog> {
  List<({String name, String fp})> keys = const [];
  String? error, done;
  final roomC = TextEditingController();
  String? roomNote;

  @override
  void initState() {
    super.initState();
    _reload();
    SharedPreferences.getInstance().then((p) {
      if (mounted) setState(() => roomC.text = p.getString(roomHostKey) ?? '');
    });
  }

  @override
  void dispose() {
    roomC.dispose();
    super.dispose();
  }

  /// компьютер кабинета: имя ПК (Teacher-604) или IP; пусто - все привязанные компьютеры
  Future<void> _saveRoom() async {
    final v = roomC.text.trim();
    final ok = v.isEmpty || RegExp(r'^[A-Za-z0-9][A-Za-z0-9._-]{0,62}$').hasMatch(v);
    if (!ok) {
      setState(() => roomNote = 'Имя компьютера — латиница, цифры, точка и дефис (например Teacher-604) или IP вида 192.168.0.10');
      return;
    }
    final p = await SharedPreferences.getInstance();
    if (v.isEmpty) {
      await p.remove(roomHostKey);
    } else {
      await p.setString(roomHostKey, v);
    }
    if (mounted) {
      setState(() => roomNote = v.isEmpty
          ? 'Компьютер кабинета не задан: показываются все привязанные компьютеры.'
          : 'Сохранено: доска показывает и подключается только к «$v».');
    }
  }

  Future<void> _reload() async {
    final l = await widget.load();
    if (mounted) setState(() => keys = l);
  }

  Future<void> _pick() async {
    final r = await widget.pick();
    if (!mounted) return;
    setState(() {
      error = r == null || r == 'cancel' || r == 'busy' ? null : keyError(r);
      done = r == null ? 'Ключ загружен. Компьютер администратора привяжет доску сам.' : null;
    });
    await _reload();
  }

  @override
  Widget build(BuildContext context) => Dialog(
        shape: RoundedRectangleBorder(borderRadius: BorderRadius.circular(Radii.xl)),
        insetPadding: const EdgeInsets.all(24),
        child: ConstrainedBox(
          constraints: const BoxConstraints(maxWidth: 620),
          child: SingleChildScrollView(
            padding: const EdgeInsets.all(28),
            child: Column(
              mainAxisSize: MainAxisSize.min,
              crossAxisAlignment: CrossAxisAlignment.stretch,
              children: [
                Text('Ключ администратора', style: T.h2),
                const SizedBox(height: 6),
                const Text(
                  'Как у компьютеров в Veyon: загрузите открытый ключ (файл key из C:\\ProgramData\\Veyon\\keys\\public\\<имя> '
                  'на компьютере администратора, например с флешки). Компьютер администратора сам привяжет эту доску, '
                  'когда она заведена в Veyon Configurator (кабинет, IP, MAC), - код вводить не нужно.',
                  style: T.small,
                ),
                const SizedBox(height: 18),
                if (keys.isEmpty)
                  const Text('Ключ не загружен.', style: T.small)
                else
                  for (final k in keys)
                    Container(
                      key: ValueKey('key-${k.fp}'),
                      margin: const EdgeInsets.only(bottom: 10),
                      padding: const EdgeInsets.symmetric(horizontal: 16, vertical: 12),
                      decoration: BoxDecoration(
                        color: C.successBg,
                        borderRadius: BorderRadius.circular(Radii.lg),
                        border: Border.all(color: C.success),
                      ),
                      child: Row(children: [
                        const Icon(Icons.key_rounded, color: C.success),
                        const SizedBox(width: 12),
                        Expanded(
                          child: Column(crossAxisAlignment: CrossAxisAlignment.start, children: [
                            Text(k.name, style: T.h3),
                            Text('Отпечаток ${k.fp}', style: T.small),
                          ]),
                        ),
                        SecondaryButton(
                          label: 'Убрать',
                          onPressed: () async {
                            await widget.remove(k.fp);
                            await _reload();
                          },
                        ),
                      ]),
                    ),
                if (error != null && error!.isNotEmpty) ...[
                  const SizedBox(height: 8),
                  Text(error!, style: T.small.copyWith(color: C.error)),
                ],
                if (done != null) ...[
                  const SizedBox(height: 8),
                  Text(done!, style: T.small.copyWith(color: C.successText)),
                ],
                const SizedBox(height: 22),
                Text('Компьютер кабинета', style: T.h3),
                const SizedBox(height: 4),
                const Text(
                  'Имя компьютера преподавателя (например Teacher-604) или его IP. Доска показывает и подключается только к нему, '
                  'компьютеры других кабинетов в списке не появляются. Общего поиска компьютеров в сети нет.',
                  style: T.small,
                ),
                const SizedBox(height: 10),
                Row(children: [
                  Expanded(
                    child: TextField(
                      key: const ValueKey('roomHost'),
                      controller: roomC,
                      autocorrect: false,
                      enableSuggestions: false,
                      textInputAction: TextInputAction.done,
                      onSubmitted: (_) => _saveRoom(),
                      onChanged: (_) => setState(() => roomNote = null),
                      style: T.body.copyWith(fontSize: 18, fontWeight: FontWeight.w500),
                      decoration: InputDecoration(
                        hintText: 'Teacher-604',
                        prefixIcon: const Icon(Icons.computer_rounded, color: C.text2),
                        filled: true,
                        fillColor: C.bg2,
                        border: OutlineInputBorder(borderRadius: BorderRadius.circular(Radii.md)),
                      ),
                    ),
                  ),
                  const SizedBox(width: 12),
                  SecondaryButton(label: 'Сохранить', onPressed: _saveRoom),
                ]),
                if (roomNote != null) ...[
                  const SizedBox(height: 8),
                  Text(roomNote!, style: T.small),
                ],
                const SizedBox(height: 18),
                Wrap(alignment: WrapAlignment.end, spacing: 12, runSpacing: 12, children: [
                  SecondaryButton(label: 'Закрыть', onPressed: () => Navigator.of(context).pop()),
                  PrimaryButton(label: 'Выбрать файл ключа', icon: Icons.folder_open_rounded, onPressed: _pick),
                ]),
              ],
            ),
          ),
        ),
      );
}

Future<void> showKeyDialog(BuildContext context) => showDialog<void>(
      context: context,
      barrierColor: const Color(0x661C1D21),
      builder: (_) => const KeyDialog(),
    );

bool setupDone(SetupStatus s) => s.control && s.install;

/// Показать окно, если что-то не включено. true - окно было показано.
Future<bool> showSetupIfNeeded(BuildContext context) async {
  final s = await BoardSetup.status();
  if (s == null || setupDone(s) || !context.mounted) return false;
  await showDialog<void>(
    context: context,
    barrierDismissible: false,
    barrierColor: const Color(0x661C1D21),
    builder: (_) => SetupDialog(initial: s),
  );
  return true;
}

class SetupDialog extends StatefulWidget {
  const SetupDialog({super.key, required this.initial, this.poll = BoardSetup.status, this.open = BoardSetup.open});
  final SetupStatus initial;
  final Future<SetupStatus?> Function() poll;
  final Future<void> Function(String what) open;
  @override
  State<SetupDialog> createState() => _SetupDialogState();
}

class _SetupDialogState extends State<SetupDialog> {
  late SetupStatus s = widget.initial;
  Timer? _t;

  @override
  void initState() {
    super.initState();
    _t = Timer.periodic(const Duration(seconds: 1), (_) async {
      final n = await widget.poll();
      if (n == null || !mounted) return;
      setState(() => s = n);
      if (setupDone(n)) {
        _t?.cancel();
        Future.delayed(const Duration(milliseconds: 900), () => mounted ? Navigator.of(context).pop() : null);
      }
    });
  }

  @override
  void dispose() {
    _t?.cancel();
    super.dispose();
  }

  Widget _step(int n, String title, String how, bool done, String what, {Widget? extra}) => Container(
        margin: const EdgeInsets.only(bottom: 14),
        padding: const EdgeInsets.all(18),
        decoration: BoxDecoration(
          color: done ? C.successBg : C.bg2,
          borderRadius: BorderRadius.circular(Radii.lg),
          border: Border.all(color: done ? C.success : C.border),
        ),
        child: Row(crossAxisAlignment: CrossAxisAlignment.start, children: [
          Container(
            width: 36,
            height: 36,
            alignment: Alignment.center,
            decoration: BoxDecoration(color: done ? C.success : C.primary, shape: BoxShape.circle),
            child: done
                ? const Icon(Icons.check_rounded, color: Colors.white, size: 22)
                : Text('$n', style: T.button.copyWith(color: Colors.white)),
          ),
          const SizedBox(width: 16),
          Expanded(
            child: Column(crossAxisAlignment: CrossAxisAlignment.start, children: [
              Text(title, style: T.h3),
              const SizedBox(height: 4),
              Text(done ? 'Включено.' : how, style: T.small),
              if (!done) ...[
                const SizedBox(height: 12),
                PrimaryButton(label: 'Открыть настройку', icon: Icons.open_in_new_rounded, onPressed: () => widget.open(what)),
                if (extra != null) ...[const SizedBox(height: 12), extra],
              ],
            ]),
          ),
        ]),
      );

  @override
  Widget build(BuildContext context) => Dialog(
        shape: RoundedRectangleBorder(borderRadius: BorderRadius.circular(Radii.xl)),
        insetPadding: const EdgeInsets.all(24),
        child: ConstrainedBox(
          constraints: const BoxConstraints(maxWidth: 620),
          child: SingleChildScrollView(
            padding: const EdgeInsets.all(28),
            child: Column(
              mainAxisSize: MainAxisSize.min,
              crossAxisAlignment: CrossAxisAlignment.stretch,
              children: [
                Text('Настройка доски', style: T.h2),
                const SizedBox(height: 6),
                const Text(
                  'Два разрешения, чтобы преподаватель видел этот экран на компьютере, управлял доской и обновлял приложение без флешки. '
                  'Нужно один раз. Нажмите «Открыть настройку», включите переключатель и вернитесь кнопкой «Назад».',
                  style: T.small,
                ),
                const SizedBox(height: 20),
                _step(1, 'Управление доской с компьютера',
                    'Откроются «Спец. возможности». Выберите «CaspianScreen: управление с ПК» (бывает в разделе «Установленные службы» или «Скачанные приложения»), включите и нажмите «Разрешить».',
                    s.control, 'control',
                    extra: s.sdk >= 33
                        ? Column(crossAxisAlignment: CrossAxisAlignment.start, children: [
                            const Text(
                              'Переключатель серый и пишет «Ограниченная настройка»? Нажмите кнопку ниже, в правом верхнем углу ⋮ → '
                              '«Разрешить ограниченные настройки», затем снова «Открыть настройку».',
                              style: T.small,
                            ),
                            const SizedBox(height: 10),
                            SecondaryButton(label: 'Сведения о приложении', icon: Icons.info_outline_rounded, onPressed: () => widget.open('appinfo')),
                          ])
                        : null),
                _step(2, 'Обновления с компьютера',
                    'Откроется «Установка неизвестных приложений» для CaspianScreen. Включите «Разрешить установку из этого источника».',
                    s.install, 'install'),
                const SizedBox(height: 6),
                Align(
                  alignment: Alignment.centerRight,
                  child: SecondaryButton(label: setupDone(s) ? 'Готово' : 'Позже', onPressed: () => Navigator.of(context).pop()),
                ),
              ],
            ),
          ),
        ),
      );
}
