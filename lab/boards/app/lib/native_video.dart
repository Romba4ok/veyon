// Низкозадержочный приёмник потока /stream2 (Kotlin: NativeVideo): кадры H.264 и AAC идут прямо в системные декодеры, картинка - в текстуру.
// Здесь только канал и виджет; соединение, разбор кадров и декодеры живут в Kotlin.
import 'package:flutter/material.dart';
import 'package:flutter/services.dart';

class NativeVideo {
  NativeVideo({required this.onEvent}) {
    _ch.setMethodCallHandler((call) async {
      if (call.method == 'event' && call.arguments is Map) onEvent(Map<String, dynamic>.from(call.arguments as Map));
    });
  }
  static const _ch = MethodChannel('caspian/video');
  final void Function(Map<String, dynamic>) onEvent;
  int? textureId;

  /// Создаёт текстуру (один раз). false - на этом устройстве канала нет (тесты, старая сборка): остаётся обычный плеер.
  Future<bool> ensure() async {
    if (textureId != null) return true;
    try {
      textureId = await _ch.invokeMethod<int>('create');
    } catch (_) {
      textureId = null;
    }
    return textureId != null;
  }

  Future<void> open(String url) async {
    try {
      await _ch.invokeMethod('open', {'url': url});
    } catch (_) {}
  }

  Future<void> stop() async {
    try {
      await _ch.invokeMethod('stop');
    } catch (_) {}
  }
}

/// Картинка из текстуры в своих пропорциях (чёрные поля по бокам или сверху и снизу).
class NativeSurface extends StatelessWidget {
  const NativeSurface({super.key, required this.textureId, required this.width, required this.height});
  final int textureId;
  final int width, height;
  @override
  Widget build(BuildContext context) => ColoredBox(
        color: Colors.black,
        child: width <= 0 || height <= 0
            ? const SizedBox.expand()
            : Center(child: AspectRatio(aspectRatio: width / height, child: Texture(textureId: textureId))),
      );
}
