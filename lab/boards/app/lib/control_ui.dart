// Вид режима «Управление»: плашка-индикатор, панель инструментов поверх трансляции, всплывающее сообщение.
// Только вид: жесты, сеанс и события - в control.dart и main.dart. Оформление - из ui.dart.
import 'package:flutter/material.dart';

import 'ui.dart';

enum CtlSection { keys, combos, slides, text }

const _sectionNames = {CtlSection.keys: 'Клавиши', CtlSection.combos: 'Сочетания', CtlSection.slides: 'Презентация', CtlSection.text: 'Текст'};

/// Кнопка панели: подпись или значок, 48 dp в высоту, светлая на тёмной панели; выбранная - фирменная.
class _PanelBtn extends StatelessWidget {
  const _PanelBtn({required this.onTap, this.label, this.icon, this.selected = false, this.tooltip, this.minWidth = 56});
  final VoidCallback onTap;
  final String? label, tooltip;
  final IconData? icon;
  final bool selected;
  final double minWidth;
  @override
  Widget build(BuildContext context) {
    final child = Material(
      color: selected ? C.action : Colors.white.withValues(alpha: 0.14),
      borderRadius: BorderRadius.circular(Radii.md),
      child: InkWell(
        borderRadius: BorderRadius.circular(Radii.md),
        onTap: onTap,
        child: ConstrainedBox(
          constraints: BoxConstraints(minWidth: minWidth, minHeight: 48),
          child: Padding(
            padding: const EdgeInsets.symmetric(horizontal: 14),
            child: Row(
              mainAxisSize: MainAxisSize.min,
              mainAxisAlignment: MainAxisAlignment.center,
              children: [
                if (icon != null) Icon(icon, size: 22, color: Colors.white),
                if (icon != null && label != null) const SizedBox(width: 8),
                if (label != null) Text(label!, style: T.button.copyWith(fontSize: 15, color: Colors.white)),
              ],
            ),
          ),
        ),
      ),
    );
    return Semantics(button: true, selected: selected, label: tooltip ?? label, excludeSemantics: true, child: child);
  }
}

/// Панель управления. [onKey] получает имя клавиши ПК (ESC, ENTER, LEFT, F5...), [onCombo] - список клавиш сочетания,
/// [onText] - прежний и новый текст поля ввода (разницу в события превращает control.dart).
class ControlBar extends StatelessWidget {
  const ControlBar({
    super.key,
    required this.visible,
    required this.title,
    required this.touchpad,
    required this.section,
    required this.onTouchpad,
    required this.onSection,
    required this.onKey,
    required this.onCombo,
    required this.onText,
    required this.onExit,
  });
  final bool visible, touchpad;
  final String title;
  final CtlSection section;
  final ValueChanged<bool> onTouchpad;
  final ValueChanged<CtlSection> onSection;
  final ValueChanged<String> onKey;
  final ValueChanged<List<String>> onCombo;
  final void Function(String prev, String next) onText;
  final VoidCallback onExit;

  @override
  Widget build(BuildContext context) {
    final compact = MediaQuery.sizeOf(context).width < 600;
    Widget keys(List<(String?, IconData?, String)> l) => Wrap(
          spacing: 8,
          runSpacing: 8,
          children: [for (final (label, icon, vk) in l) _PanelBtn(label: label, icon: icon, tooltip: label ?? vk, onTap: () => onKey(vk))],
        );
    final content = switch (section) {
      CtlSection.keys => keys(const [
          ('Esc', null, 'ESC'),
          ('Enter', null, 'ENTER'),
          ('Tab', null, 'TAB'),
          (null, Icons.backspace_outlined, 'BACK'),
          (null, Icons.arrow_back_rounded, 'LEFT'),
          (null, Icons.arrow_upward_rounded, 'UP'),
          (null, Icons.arrow_downward_rounded, 'DOWN'),
          (null, Icons.arrow_forward_rounded, 'RIGHT'),
        ]),
      CtlSection.combos => Wrap(
          spacing: 8,
          runSpacing: 8,
          children: [
            for (final c in const [['CTRL', 'C'], ['CTRL', 'V'], ['CTRL', 'Z'], ['CTRL', 'S'], ['ALT', 'TAB']])
              _PanelBtn(label: c.map((k) => k[0] + k.substring(1).toLowerCase()).join('+'), onTap: () => onCombo(c)),
            _PanelBtn(label: 'F5', onTap: () => onKey('F5')),
          ],
        ),
      CtlSection.slides => Wrap(
          spacing: 10,
          runSpacing: 10,
          children: [
            _PanelBtn(icon: Icons.arrow_back_rounded, label: 'Назад', minWidth: 120, onTap: () => onKey('LEFT')),
            _PanelBtn(icon: Icons.arrow_forward_rounded, label: 'Вперёд', minWidth: 120, onTap: () => onKey('RIGHT')),
            _PanelBtn(icon: Icons.slideshow_rounded, label: 'Показ (F5)', minWidth: 120, onTap: () => onKey('F5')),
            _PanelBtn(icon: Icons.close_rounded, label: 'Выйти (Esc)', minWidth: 120, onTap: () => onKey('ESC')),
          ],
        ),
      CtlSection.text => _TextEntry(onText: onText, onEnter: () => onKey('ENTER')),
    };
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
                margin: EdgeInsets.all(compact ? 10 : 20),
                constraints: BoxConstraints(maxWidth: 980, maxHeight: MediaQuery.sizeOf(context).height * 0.8),
                padding: const EdgeInsets.all(14),
                decoration: BoxDecoration(
                  color: C.ink.withValues(alpha: 0.92),
                  borderRadius: BorderRadius.circular(Radii.xl - 4),
                  border: Border.all(color: Colors.white.withValues(alpha: 0.08)),
                ),
                child: SingleChildScrollView(
                  child: Column(
                    mainAxisSize: MainAxisSize.min,
                    crossAxisAlignment: CrossAxisAlignment.stretch,
                    children: [
                      Row(
                        children: [
                          const _Live(),
                          const SizedBox(width: 8),
                          Text('Управление включено', style: T.h3.copyWith(color: Colors.white, fontSize: 16)),
                          const SizedBox(width: 10),
                          Expanded(child: Text(title, style: T.meta.copyWith(color: Colors.white.withValues(alpha: 0.72)), maxLines: 1, overflow: TextOverflow.ellipsis)),
                        ],
                      ),
                      const SizedBox(height: 12),
                      Wrap(
                        spacing: 8,
                        runSpacing: 8,
                        crossAxisAlignment: WrapCrossAlignment.center,
                        children: [
                          _PanelBtn(icon: Icons.touch_app_rounded, label: 'Прямое', selected: !touchpad, onTap: () => onTouchpad(false)),
                          _PanelBtn(icon: Icons.mouse_outlined, label: 'Тачпад', selected: touchpad, onTap: () => onTouchpad(true)),
                          const SizedBox(width: 6),
                          for (final s in CtlSection.values) _PanelBtn(label: _sectionNames[s], selected: s == section, onTap: () => onSection(s)),
                          const SizedBox(width: 6),
                          _PanelBtn(icon: Icons.visibility_outlined, label: 'Просмотр', onTap: onExit, tooltip: 'Завершить управление'),
                        ],
                      ),
                      const SizedBox(height: 12),
                      content,
                    ],
                  ),
                ),
              ),
            ),
          ),
        ),
      ),
    );
  }
}

class _Live extends StatelessWidget {
  const _Live();
  @override
  Widget build(BuildContext context) => Container(width: 9, height: 9, decoration: const BoxDecoration(color: C.success, shape: BoxShape.circle));
}

/// Поле набора: системная клавиатура -> разница с прежним текстом уходит на ПК. Enter отправляет клавишу и очищает поле.
class _TextEntry extends StatefulWidget {
  const _TextEntry({required this.onText, required this.onEnter});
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

  @override
  Widget build(BuildContext context) => Row(
        children: [
          Expanded(
            child: TextField(
              controller: c,
              focusNode: focus,
              autofocus: true,
              autocorrect: false,
              enableSuggestions: false,
              maxLines: 1,
              textInputAction: TextInputAction.send,
              style: T.body.copyWith(color: Colors.white),
              cursorColor: C.primary,
              onChanged: _changed,
              onEditingComplete: () {
                widget.onEnter();
                _clear();
                focus.requestFocus(); // клавиатура остаётся: можно набирать дальше
              },
              decoration: InputDecoration(
                hintText: 'Печатайте здесь: текст появится на компьютере',
                hintStyle: T.body.copyWith(color: Colors.white.withValues(alpha: 0.5)),
                filled: true,
                fillColor: Colors.white.withValues(alpha: 0.1),
                contentPadding: const EdgeInsets.symmetric(horizontal: 16, vertical: 14),
                border: OutlineInputBorder(borderRadius: BorderRadius.circular(Radii.md), borderSide: BorderSide.none),
                focusedBorder: OutlineInputBorder(borderRadius: BorderRadius.circular(Radii.md), borderSide: const BorderSide(color: C.primary, width: 2)),
              ),
            ),
          ),
          const SizedBox(width: 8),
          _PanelBtn(
            icon: Icons.keyboard_return_rounded,
            tooltip: 'Enter',
            onTap: () {
              widget.onEnter();
              _clear();
              focus.requestFocus();
            },
          ),
        ],
      );
}

/// Всегда видимый значок режима «Управление включено» у верхнего края; касание открывает панель.
/// Обычные касания по экрану он не перехватывает (занимает только свою площадь).
class ControlPill extends StatelessWidget {
  const ControlPill({super.key, required this.visible, required this.onTap});
  final bool visible;
  final VoidCallback onTap;
  @override
  Widget build(BuildContext context) => IgnorePointer(
        ignoring: !visible,
        child: AnimatedOpacity(
          opacity: visible ? 1 : 0,
          duration: Motion.base,
          child: SafeArea(
            bottom: false,
            child: Align(
              alignment: Alignment.topCenter,
              child: Semantics(
                button: true,
                label: 'Управление включено. Открыть панель',
                excludeSemantics: true,
                child: GestureDetector(
                  behavior: HitTestBehavior.opaque,
                  onTap: onTap,
                  child: Padding(
                    padding: const EdgeInsets.fromLTRB(16, 6, 16, 10),
                    child: Container(
                      height: 36,
                      padding: const EdgeInsets.symmetric(horizontal: 14),
                      decoration: BoxDecoration(
                        color: C.ink.withValues(alpha: 0.82),
                        borderRadius: BorderRadius.circular(18),
                        border: Border.all(color: Colors.white.withValues(alpha: 0.1)),
                      ),
                      child: Row(
                        mainAxisSize: MainAxisSize.min,
                        children: [
                          const _Live(),
                          const SizedBox(width: 8),
                          Text('Управление включено', style: T.meta.copyWith(color: Colors.white, fontSize: 14)),
                          const SizedBox(width: 4),
                          const Icon(Icons.expand_more_rounded, size: 20, color: Colors.white),
                        ],
                      ),
                    ),
                  ),
                ),
              ),
            ),
          ),
        ),
      );
}

/// Короткое сообщение внизу экрана: почему управление не началось или остановилось.
class ToastPill extends StatelessWidget {
  const ToastPill({super.key, required this.text});
  final String text;
  @override
  Widget build(BuildContext context) => SafeArea(
        child: Align(
          alignment: Alignment.bottomCenter,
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
