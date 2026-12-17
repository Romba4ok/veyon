package com.example.board_viewer

// Чистая логика раздела «Файлы» без Android: разбор ответов ПК, ограничение скорости, обрезка истории.
// Проверяется JVM-тестом src/test/.../ShareCheck.kt.
object ShareLogic {
    /** Ответ ПК на POST /files/put -> код ошибки для Dart (тексты там); "ok" - файл принят. */
    fun errorCode(status: Int, body: String): String {
        val t = body.trim()
        return when {
            status in 200..299 -> "ok"
            status == 0 -> "net"
            status == 413 -> "too_large"
            status == 507 -> "no_space"
            status == 422 -> "bad_sha"
            status == 429 -> "limit"
            status == 403 && t.startsWith("no permission") -> "perm"
            status == 403 && t.startsWith("blocked") -> "blocked"
            status == 403 && t.startsWith("expired") -> "expired"
            status == 403 && (t.startsWith("revoked") || t.startsWith("unknown device")) -> "revoked"
            status == 403 -> "sig"
            status == 400 -> "bad_request"
            else -> "other"
        }
    }

    /**
     * Потолок скорости отправки, пока на доске идёт показ экрана: [delay] говорит, сколько ждать после очередного куска.
     * Окно в секунду: накопленный «долг» скорости не копится, пауза в передаче не даёт потом всплеска.
     */
    class Throttle(private val limitBps: Long) {
        private var t0 = Long.MIN_VALUE
        private var bytes = 0L

        fun delay(nowMs: Long, n: Int): Long {
            if (t0 == Long.MIN_VALUE || nowMs - t0 >= 1000) {
                t0 = nowMs
                bytes = 0
            }
            bytes += n
            return maxOf(0L, bytes * 1000 / limitBps - (nowMs - t0))
        }
    }

    /** Список «новые сверху»: оставляет не больше [max], выбрасывая самые старые из законченных ([done]); незаконченные не теряются. */
    fun <T> trim(list: List<T>, max: Int, done: (T) -> Boolean): List<T> {
        var over = list.size - max
        if (over <= 0) return list
        val drop = HashSet<Int>()
        for (i in list.indices.reversed()) {
            if (over <= 0) break
            if (done(list[i])) {
                drop.add(i)
                over--
            }
        }
        return list.filterIndexed { i, _ -> i !in drop }
    }
}
