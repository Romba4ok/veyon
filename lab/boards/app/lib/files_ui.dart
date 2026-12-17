// Вид раздела «Файлы» и вкладок главного экрана. Только вид: передачи и их состояние - в share.dart и main.dart.
import 'package:flutter/material.dart';

import 'share.dart';
import 'ui.dart';

/// Вкладки главного экрана: «Компьютеры» и «Файлы».
class MainTabs extends StatelessWidget {
  const MainTabs({super.key, required this.files, required this.onChanged, this.active = 0});
  final bool files;
  final int active; // сколько передач идёт: число на вкладке «Файлы»
  final ValueChanged<bool> onChanged;
  @override
  Widget build(BuildContext context) {
    final compact = layoutOf(MediaQuery.sizeOf(context)) != Layout.wide;
    final pad = compact ? 20.0 : 40.0;
    Widget tab(String label, IconData icon, bool on, bool toFiles) => Expanded(
          child: Semantics(
            button: true,
            selected: on,
            child: Material(
              color: on ? C.bg : Colors.transparent,
              borderRadius: BorderRadius.circular(Radii.md),
              child: InkWell(
                borderRadius: BorderRadius.circular(Radii.md),
                onTap: () => onChanged(toFiles),
                child: Container(
                  height: 48,
                  alignment: Alignment.center,
                  decoration: BoxDecoration(
                    borderRadius: BorderRadius.circular(Radii.md),
                    border: Border.all(color: on ? C.primary : Colors.transparent, width: 1.5),
                  ),
                  child: Row(
                    mainAxisSize: MainAxisSize.min,
                    children: [
                      Icon(icon, size: 20, color: on ? C.orangeText : C.text2),
                      const SizedBox(width: 8),
                      Flexible(child: Text(label, style: T.button.copyWith(fontSize: 15, color: on ? C.text : C.text2), maxLines: 1, overflow: TextOverflow.ellipsis)),
                      if (toFiles && active > 0) ...[
                        const SizedBox(width: 8),
                        Container(
                          padding: const EdgeInsets.symmetric(horizontal: 7, vertical: 1),
                          decoration: BoxDecoration(color: C.action, borderRadius: BorderRadius.circular(10)),
                          child: Text('$active', style: T.meta.copyWith(color: Colors.white)),
                        ),
                      ],
                    ],
                  ),
                ),
              ),
            ),
          ),
        );
    return Padding(
      padding: EdgeInsets.fromLTRB(pad, 4, pad, 0),
      child: Align(
        alignment: Alignment.centerLeft,
        child: ConstrainedBox(
          constraints: const BoxConstraints(maxWidth: 420),
          child: Container(
            padding: const EdgeInsets.all(4),
            decoration: BoxDecoration(color: C.border.withValues(alpha: 0.6), borderRadius: BorderRadius.circular(Radii.md + 4)),
            child: Row(children: [tab('Компьютеры', Icons.desktop_windows_outlined, !files, false), tab('Файлы', Icons.folder_outlined, files, true)]),
          ),
        ),
      ),
    );
  }
}

/// ПК как адресат файлов: canSend - у привязки есть право files_put.
class FileTarget {
  const FileTarget({required this.id, required this.name, required this.canSend, required this.online});
  final String id, name;
  final bool canSend, online;
}

class FilesView extends StatelessWidget {
  const FilesView({
    super.key,
    required this.tabs,
    required this.targets,
    required this.target,
    required this.transfers,
    required this.onTarget,
    required this.onPick,
    required this.onCancel,
    required this.onRetry,
    required this.onOpen,
    required this.onDelete,
    required this.onClear,
    required this.onAdd,
    this.onSetup,
    this.now,
  });
  final Widget tabs;
  final List<FileTarget> targets;
  final String? target;
  final List<Transfer> transfers;
  final ValueChanged<String> onTarget, onCancel, onRetry, onOpen, onDelete;
  final VoidCallback onPick, onClear, onAdd;
  final VoidCallback? onSetup;
  final DateTime? now; // для снимков: фиксированное «сейчас»

  @override
  Widget build(BuildContext context) {
    final layout = layoutOf(MediaQuery.sizeOf(context));
    final compact = layout != Layout.wide;
    final pad = compact ? 20.0 : 40.0;
    final cur = targets.where((t) => t.id == target).firstOrNull;
    final finished = transfers.any((t) => !t.active);
    return ColoredBox(
      color: C.bg2,
      child: SafeArea(
        child: Column(
          crossAxisAlignment: CrossAxisAlignment.stretch,
          children: [
            AppHeader(
              compact: compact,
              trailing: [
                if (onSetup != null)
                  compact
                      ? SquareIconButton(icon: Icons.admin_panel_settings_outlined, tooltip: 'Удалённое управление', onPressed: onSetup!)
                      : SecondaryButton(label: 'Удалённое управление', icon: Icons.admin_panel_settings_outlined, onPressed: onSetup),
              ],
            ),
            tabs,
            Expanded(
              child: SingleChildScrollView(
                padding: EdgeInsets.fromLTRB(pad, compact ? 14 : 24, pad, 28),
                child: Align(
                  alignment: Alignment.topCenter,
                  child: ConstrainedBox(
                    constraints: const BoxConstraints(maxWidth: 860),
                    child: Column(
                      crossAxisAlignment: CrossAxisAlignment.stretch,
                      children: [
                        _SendCard(targets: targets, cur: cur, onTarget: onTarget, onPick: onPick, onAdd: onAdd, compact: compact),
                        const SizedBox(height: 22),
                        Row(
                          children: [
                            Expanded(child: Text('Передачи', style: compact ? T.h3 : T.h2)),
                            if (finished) SecondaryButton(label: 'Очистить список', icon: Icons.clear_all_rounded, dense: true, onPressed: onClear),
                          ],
                        ),
                        const SizedBox(height: 12),
                        if (transfers.isEmpty)
                          const _NoTransfers()
                        else
                          for (final t in transfers)
                            Padding(
                              padding: const EdgeInsets.only(bottom: 10),
                              child: _TransferCard(t: t, now: now ?? DateTime.now(), onCancel: onCancel, onRetry: onRetry, onOpen: onOpen, onDelete: onDelete),
                            ),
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

BoxDecoration _card({bool selected = false}) => BoxDecoration(
      color: selected ? C.primarySurface : C.card,
      borderRadius: BorderRadius.circular(Radii.lg + 2),
      border: Border.all(color: selected ? C.primary : C.border, width: selected ? 1.5 : 1),
      boxShadow: shadowCard,
    );

class _SendCard extends StatelessWidget {
  const _SendCard({required this.targets, required this.cur, required this.onTarget, required this.onPick, required this.onAdd, required this.compact});
  final List<FileTarget> targets;
  final FileTarget? cur;
  final ValueChanged<String> onTarget;
  final VoidCallback onPick, onAdd;
  final bool compact;
  @override
  Widget build(BuildContext context) {
    final t = cur;
    return Container(
      padding: EdgeInsets.all(compact ? 16 : 22),
      decoration: _card(),
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.stretch,
        children: [
          Text('Отправить на компьютер', style: compact ? T.h3 : T.h2),
          const SizedBox(height: 4),
          Text('Файлы с этой доски попадут в папку CaspianShare на компьютере.', style: T.small),
          const SizedBox(height: 14),
          if (targets.isEmpty) ...[
            Text('Сначала добавьте компьютер.', style: T.body),
            const SizedBox(height: 12),
            Align(alignment: Alignment.centerLeft, child: PrimaryButton(label: 'Добавить компьютер', icon: Icons.add_rounded, onPressed: onAdd)),
          ] else ...[
            Wrap(
              spacing: 10,
              runSpacing: 10,
              children: [
                for (final h in targets)
                  Semantics(
                    button: true,
                    selected: h.id == t?.id,
                    child: Material(
                      color: h.id == t?.id ? C.primarySurface : C.bg,
                      borderRadius: BorderRadius.circular(Radii.md),
                      child: InkWell(
                        borderRadius: BorderRadius.circular(Radii.md),
                        onTap: () => onTarget(h.id),
                        child: Container(
                          constraints: const BoxConstraints(minHeight: 48),
                          padding: const EdgeInsets.symmetric(horizontal: 14),
                          decoration: BoxDecoration(
                            borderRadius: BorderRadius.circular(Radii.md),
                            border: Border.all(color: h.id == t?.id ? C.primary : C.border, width: 1.5),
                          ),
                          child: Row(
                            mainAxisSize: MainAxisSize.min,
                            children: [
                              Container(width: 8, height: 8, decoration: BoxDecoration(color: h.online ? C.success : const Color(0xFFB4B7BD), shape: BoxShape.circle)),
                              const SizedBox(width: 8),
                              Flexible(child: Text(roomTitle(h.name), style: T.body.copyWith(fontSize: 15, fontWeight: FontWeight.w500), maxLines: 1, overflow: TextOverflow.ellipsis)),
                            ],
                          ),
                        ),
                      ),
                    ),
                  ),
              ],
            ),
            const SizedBox(height: 14),
            if (t != null && !t.canSend)
              Padding(
                padding: const EdgeInsets.only(bottom: 12),
                child: Text('У этого компьютера нет права принимать файлы с доски. Его включает администратор в окне CaspianScreen.', style: T.small.copyWith(color: C.orangeText)),
              ),
            Align(
              alignment: Alignment.centerLeft,
              child: PrimaryButton(label: 'Выбрать файлы', icon: Icons.upload_file_rounded, expand: compact, onPressed: t != null && t.canSend ? onPick : null),
            ),
          ],
        ],
      ),
    );
  }
}

class _NoTransfers extends StatelessWidget {
  const _NoTransfers();
  @override
  Widget build(BuildContext context) => Container(
        padding: const EdgeInsets.symmetric(horizontal: 20, vertical: 32),
        decoration: _card(),
        child: Column(
          children: [
            const Icon(Icons.swap_vert_rounded, size: 36, color: C.text2),
            const SizedBox(height: 10),
            Text('Передач пока нет', style: T.h3, textAlign: TextAlign.center),
            const SizedBox(height: 4),
            Text('Файлы, которые вы отправите на компьютер или получите с него, появятся здесь.', style: T.small, textAlign: TextAlign.center),
          ],
        ),
      );
}

class _TransferCard extends StatelessWidget {
  const _TransferCard({required this.t, required this.now, required this.onCancel, required this.onRetry, required this.onOpen, required this.onDelete});
  final Transfer t;
  final DateTime now;
  final ValueChanged<String> onCancel, onRetry, onOpen, onDelete;
  @override
  Widget build(BuildContext context) {
    final bad = t.failed;
    final actions = <Widget>[
      if (t.active) SecondaryButton(label: 'Отменить', icon: Icons.close_rounded, dense: true, onPressed: () => onCancel(t.id)),
      if (!t.incoming && (t.failed || t.status == 'canceled')) PrimaryButton(label: 'Повторить', icon: Icons.refresh_rounded, dense: true, onPressed: () => onRetry(t.id)),
      if (t.incoming && t.done) PrimaryButton(label: 'Открыть', icon: Icons.open_in_new_rounded, dense: true, onPressed: () => onOpen(t.id)),
      if (!t.active) SquareIconButton(icon: Icons.delete_outline_rounded, tooltip: 'Убрать из списка', onPressed: () => onDelete(t.id)),
    ];
    return Container(
      padding: const EdgeInsets.all(14),
      decoration: _card(),
      child: Semantics(
        container: true,
        label: '${t.incoming ? 'Получено' : 'Отправка'}: ${t.name}, ${transferStatus(t)}',
        child: Column(
          crossAxisAlignment: CrossAxisAlignment.stretch,
          children: [
            Row(
              crossAxisAlignment: CrossAxisAlignment.start,
              children: [
                Container(
                  width: 44,
                  height: 44,
                  decoration: BoxDecoration(color: bad ? const Color(0xFFFDECEC) : (t.done ? C.successBg : C.primaryLight), borderRadius: BorderRadius.circular(Radii.md)),
                  child: Icon(
                    bad ? Icons.error_outline_rounded : (t.incoming ? Icons.download_rounded : Icons.upload_rounded),
                    color: bad ? const Color(0xFFC62F2F) : (t.done ? C.successText : C.orangeText),
                  ),
                ),
                const SizedBox(width: 12),
                Expanded(
                  child: Column(
                    crossAxisAlignment: CrossAxisAlignment.start,
                    children: [
                      Text(t.name, style: T.h3.copyWith(fontSize: 16), maxLines: 1, overflow: TextOverflow.ellipsis),
                      Text('${t.incoming ? 'от' : 'на'} ${roomTitle(t.host)} · ${formatWhen(t.time, now)}', style: T.small.copyWith(fontSize: 13), maxLines: 1, overflow: TextOverflow.ellipsis),
                      const SizedBox(height: 4),
                      Text(transferStatus(t), style: T.small.copyWith(color: bad ? const Color(0xFFC62F2F) : (t.done ? C.successText : C.text2)), maxLines: 3, overflow: TextOverflow.ellipsis),
                      if (t.status == 'sending') ...[
                        const SizedBox(height: 8),
                        ClipRRect(
                          borderRadius: BorderRadius.circular(4),
                          child: LinearProgressIndicator(value: t.progress, minHeight: 6, color: C.primary, backgroundColor: C.primaryLight),
                        ),
                      ],
                    ],
                  ),
                ),
              ],
            ),
            if (actions.isNotEmpty) ...[
              const SizedBox(height: 12),
              Wrap(alignment: WrapAlignment.end, spacing: 10, runSpacing: 10, crossAxisAlignment: WrapCrossAlignment.center, children: actions),
            ],
          ],
        ),
      ),
    );
  }
}
