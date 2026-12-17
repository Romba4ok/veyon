package com.example.board_viewer

import java.math.BigInteger
import java.net.URLEncoder
import java.security.MessageDigest
import java.security.SecureRandom
import javax.crypto.Mac
import javax.crypto.spec.SecretKeySpec

// Криптография привязки к ПК (docs/PROTOCOL.md §2, §5): DH группа 14, HMAC-шаги сопряжения, подпись запросов, очистка имён файлов.
// Без Android: проверяется JVM-тестом на docs/protocol-vectors.json (src/test/.../HostCryptoCheck.kt), как Sign.kt.
object HostCrypto {
    // Простое число группы 14 (RFC 3526, 2048 бит) - тот же, что в docs/dh-prime.hex
    val P = BigInteger(
        "ffffffffffffffffc90fdaa22168c234c4c6628b80dc1cd129024e088a67cc74" +
        "020bbea63b139b22514a08798e3404ddef9519b3cd3a431b302b0a6df25f1437" +
        "4fe1356d6d51c245e485b576625e7ec6f44c42e9a637ed6b0bff5cb6f406b7ed" +
        "ee386bfb5a899fa5ae9f24117c4b1fe649286651ece45b3dc2007cb8a163bf05" +
        "98da48361c55d39a69163fa8fd24cf5f83655d23dca3ad961c62f356208552bb" +
        "9ed529077096966d670c354e4abc9804f1746c08ca18217c32905e462e36ce3b" +
        "e39e772c180e86039b2783a2ec07a28fb5c55df06f4c52c9de2bcbf695581718" +
        "3995497cea956ae515d2261898fa051015728e5a8aacaa68ffffffffffffffff",
        16,
    )
    val G: BigInteger = BigInteger.TWO

    fun newPrivate(rnd: SecureRandom = SecureRandom()): BigInteger = BigInteger(256, rnd).setBit(255) // 256 бит, не ноль

    // Публичные значения - hex строчными без ведущих нулей (toString(16) именно так и пишет)
    fun pub(a: BigInteger): String = G.modPow(a, P).toString(16)

    fun peerOk(x: BigInteger) = x > BigInteger.ONE && x < P - BigInteger.ONE

    // S = пир^свой mod p - 256 байт big-endian
    fun shared(peer: BigInteger, a: BigInteger): ByteArray {
        val raw = peer.modPow(a, P).toByteArray()
        val out = ByteArray(256)
        val n = minOf(raw.size, 256)
        System.arraycopy(raw, raw.size - n, out, 256 - n, n) // toByteArray может добавить нулевой знаковый байт
        return out
    }

    fun transcript(pairId: String, nh: String, a: String, b: String) = "caspian-pair-v1|$pairId|$nh|$a|$b"

    fun hex(b: ByteArray) = b.joinToString("") { "%02x".format(it) }
    fun unhex(s: String): ByteArray = ByteArray(s.length / 2) { s.substring(it * 2, it * 2 + 2).toInt(16).toByte() }
    fun sha256(b: ByteArray): ByteArray = MessageDigest.getInstance("SHA-256").digest(b)

    fun hmac(key: ByteArray, msg: String): ByteArray {
        val mac = Mac.getInstance("HmacSHA256")
        mac.init(SecretKeySpec(key, "HmacSHA256"))
        return mac.doFinal(msg.toByteArray(Charsets.UTF_8))
    }

    // ключи сопряжения (S, mk) - сырые байты; ключ запросов K - hex-строка как UTF-8 (Sign.hmac)
    fun mk(s: ByteArray, code: String, t: String) = hmac(s, "mk|$code|$t")
    fun proof(mk: ByteArray, t: String) = hex(hmac(mk, "board|$t"))

    /** SAS (§5 п.4а): 4 цифры из HMAC(mk, "sas|"+T); человек сверяет их с окном подтверждения на ПК (против подмены ПК посредником). */
    fun sas(mk: ByteArray, t: String): String {
        val h = hmac(mk, "sas|$t")
        val v = h.take(4).fold(0L) { acc, b -> (acc shl 8) or (b.toLong() and 0xff) }
        return "%04d".format(v % 10000)
    }

    // Взаимная проверка (§2а): сторона доказывает, что знает K_hex. who: "host" (ПК -> доске) или "board" (доска -> ПК).
    fun proveX(k: String, who: String, c: String, a: String) = Sign.hmac(k, "$who|$c|$a")

    /** Сравнение x с ожидаемым за постоянное время; пусто/не hex - false. */
    fun xOk(k: String, who: String, c: String, a: String, x: String?): Boolean =
        x != null && MessageDigest.isEqual(proveX(k, who, c, a).toByteArray(), x.lowercase().toByteArray())

    /** Проверяет tag (так подтверждается, что Host знает код) и расшифровывает K; null - tag не сошёлся или ct не 32 байта. */
    fun openKey(mk: ByteArray, t: String, ct: String, tag: String, hostId: String): String? {
        val h64 = Regex("[0-9a-f]{64}")
        val tg = tag.lowercase()
        if (!h64.matches(ct) || !h64.matches(tg)) return null
        if (!MessageDigest.isEqual(hmac(mk, "host|$ct|$t|$hostId"), unhex(tg))) return null
        val wrap = hmac(mk, "wrap|$t")
        val c = unhex(ct)
        return hex(ByteArray(32) { (c[it].toInt() xor wrap[it].toInt()).toByte() })
    }

    // Подпись запроса §2: параметры + s = HMAC(K_hex, путь\nпараметры). Возвращает копию params с s.
    fun sign(k: String, path: String, params: Map<String, String>): Map<String, String> =
        params + ("s" to Sign.hmac(k, Sign.canon(path, params)))

    // Значения в query - percent-encode (пробел %20, не «+»): так же, как admin.raw
    fun query(params: Map<String, String>): String =
        params.entries.joinToString("&") { enc(it.key) + "=" + enc(it.value) }

    private fun enc(v: String) = URLEncoder.encode(v, "UTF-8").replace("+", "%20")

    private val RESERVED = Regex("^(con|prn|aux|nul|com[0-9]|lpt[0-9])(\\..*)?$", RegexOption.IGNORE_CASE)

    /** Имя файла от ПК -> безопасное: без путей, запрещённых символов и зарезервированных имён Windows, до 120 символов. */
    fun safeName(raw: String): String {
        var n = raw.substringAfterLast('/').substringAfterLast('\\')
        n = n.filter { it.code >= 32 && it !in "<>:\"|?*" }.trim().trimEnd('.', ' ').trimStart('.')
        if (n.length > 120) { // длинное имя режем по основе, расширение сохраняем
            val ext = n.substringAfterLast('.', "").take(10)
            n = n.take(120 - (if (ext.isEmpty()) 0 else ext.length + 1)) + (if (ext.isEmpty()) "" else ".$ext")
        }
        if (n.isEmpty()) n = "file"
        if (RESERVED.matches(n)) n = "_$n"
        return n
    }
}
