package com.example.board_viewer

import java.util.TreeSet
import javax.crypto.Mac
import javax.crypto.spec.SecretKeySpec

// Подпись запросов консоли админа (pc/admin.py: signed). Сам ключ по сети не ходит: в запросе только номер n и
// подпись s = HMAC-SHA256(ключ, путь + "\n" + параметры без s по алфавиту через &). Без Android: проверяется JVM-тестом.
object Sign {
    // Номер запроса - время ПК админа в микросекундах. Принимаем номера не старше 2 минут от самого нового
    // и только по разу: перехваченный запрос нельзя повторить. Часы доски не нужны.
    // shortcut: два ПК админа с одним ключом должны идти с разницей часов меньше 2 минут.
    const val WINDOW = 120_000_000L

    fun canon(path: String, params: Map<String, String>): String =
        path + "\n" + params.keys.filter { it != "s" }.sorted().joinToString("&") { "$it=${params[it]}" }

    fun hmac(key: String, msg: String): String {
        val mac = Mac.getInstance("HmacSHA256")
        mac.init(SecretKeySpec(key.toByteArray(Charsets.UTF_8), "HmacSHA256"))
        return mac.doFinal(msg.toByteArray(Charsets.UTF_8)).joinToString("") { "%02x".format(it) }
    }

    // floor - сохранённый на диске maxN: после перезапуска номера не выше него отвергаем, иначе перехваченный
    // запрос из окна «maxN - 2 мин» прошёл бы повторно. Законный отправитель шлёт n по своим часам, всегда растущим.
    class Guard(@Volatile var maxN: Long) {
        private val seen = TreeSet<Long>()
        private val floor = maxN

        @Synchronized
        fun accept(n: Long): Boolean {
            if (n <= floor || n <= maxN - WINDOW || !seen.add(n)) return false
            if (n > maxN) maxN = n
            seen.headSet(maxN - WINDOW).clear() // старше окна - и так отвергнем по номеру
            return true
        }
    }
}
