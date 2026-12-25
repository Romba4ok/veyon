package com.example.board_viewer

import java.security.KeyFactory
import java.security.MessageDigest
import java.security.PublicKey
import java.security.Signature
import java.security.spec.X509EncodedKeySpec

// Расчёты привязки по ключу Veyon (PROTOCOL.md §5а) без Android: строка обмена, K, ответ доски, проверка подписи RSA.
// Те же формулы - в lab/boards/host/src/AdoptKey.cpp; сверка - AdoptCheck.kt (src/test).
object AdoptCrypto {
    fun transcript(nonce: String, a: String, b: String, hostId: String, hostName: String, port: Int, addr: String) =
        "caspian-adopt-v1\n$nonce\n$a\n$b\n$hostId\n$hostName\n$port\n$addr"

    fun deriveKey(s: ByteArray, t: String): String = HostCrypto.hex(HostCrypto.hmac(s, "caspian-adopt-k|$t"))

    fun boardProof(k: String, t: String): String = Sign.hmac(k, "caspian-adopt-board|$t")

    /** Тело PEM-блока нужного вида (PUBLIC KEY) -> DER; null - блока нет. */
    fun pemBody(text: String, kind: String): ByteArray? {
        val begin = text.indexOf("-----BEGIN $kind-----")
        val end = text.indexOf("-----END $kind-----")
        if (begin < 0 || end < begin) return null
        val body = text.substring(begin + "-----BEGIN $kind-----".length, end).filter { !it.isWhitespace() }
        return try {
            base64(body)?.takeIf { it.isNotEmpty() }
        } catch (_: Exception) {
            null
        }
    }

    private const val ALPHABET = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/"

    /** Base64 без Android и без java.util.Base64 (его нет до Android 8): null - не Base64. */
    fun base64(text: String): ByteArray? {
        val s = text.filter { !it.isWhitespace() }.trimEnd('=')
        val out = java.io.ByteArrayOutputStream(s.length * 3 / 4)
        var acc = 0
        var bits = 0
        for (ch in s) {
            val v = ALPHABET.indexOf(ch)
            if (v < 0) return null
            acc = (acc shl 6) or v
            bits += 6
            if (bits >= 8) {
                bits -= 8
                out.write((acc shr bits) and 0xff)
            }
        }
        return out.toByteArray()
    }

    fun publicKey(der: ByteArray): PublicKey? = try {
        KeyFactory.getInstance("RSA").generatePublic(X509EncodedKeySpec(der))
    } catch (_: Exception) {
        null
    }

    fun fingerprint(k: PublicKey) = HostCrypto.hex(MessageDigest.getInstance("SHA-256").digest(k.encoded)).take(16).chunked(4).joinToString(":")

    fun verify(key: PublicKey, data: String, sig: ByteArray): Boolean = try {
        Signature.getInstance("SHA256withRSA").run {
            initVerify(key)
            update(data.toByteArray(Charsets.UTF_8))
            verify(sig)
        }
    } catch (_: Exception) {
        false
    }
}
