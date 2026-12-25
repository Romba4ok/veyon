package com.example.board_viewer

import android.content.Context
import android.os.Build
import android.util.Base64
import android.util.Log
import java.math.BigInteger
import java.security.PublicKey
import java.security.SecureRandom
import org.json.JSONArray
import org.json.JSONObject

// Привязка по ключу Veyon (docs/PROTOCOL.md §5а), как ПК в Veyon: в приложение загружают открытый ключ (файл
// C:\ProgramData\Veyon\keys\public\<имя>\key с ПК администратора). ПК с парным закрытым ключом сам привязывает доску:
//   GET  /h/adopt/begin -> {nonce, B, dev_id, name, model, app}  (B - наш одноразовый ключ Диффи-Хеллмана)
//   POST /h/adopt {nonce, A, host_id, host_name, port, sig}     (sig - подпись RSA-SHA256 строки обмена T закрытым ключом)
// Обе стороны выводят K из общего секрета DH, по сети K не идёт; ответ {proof} доказывает ПК, что K совпал.
// Без загруженного ключа оба запроса отвечают 403 "no key": привязка только по коду, как раньше.
object Adopt {
    private const val TAG = "Adopt"
    private const val NONCE_MS = 60_000L
    private val rnd = SecureRandom()
    private lateinit var app: Context

    fun init(ctx: Context) {
        if (!::app.isInitialized) app = ctx.applicationContext
    }

    private fun prefs() = app.getSharedPreferences("trust", Context.MODE_PRIVATE)

    // ---------- загруженные открытые ключи ----------

    /** Ключи для экрана настройки: имя, отпечаток (первые 16 знаков SHA-256 ключа). */
    @Synchronized
    fun keys(): List<Map<String, String>> {
        val a = stored()
        return List(a.length()) { val o = a.getJSONObject(it); mapOf("name" to o.optString("name"), "fp" to o.optString("fp")) }
    }

    private fun stored(): JSONArray = try {
        JSONArray(prefs().getString("keys", "[]"))
    } catch (_: Exception) {
        JSONArray()
    }

    /** Добавить ключ из текста файла. null - добавлен, иначе код ошибки: private (это закрытый ключ), bad (не ключ). */
    @Synchronized
    fun addKey(text: String, name: String): String? {
        if (text.contains("PRIVATE KEY")) return "private" // закрытому ключу на доске не место
        val der = AdoptCrypto.pemBody(text, "PUBLIC KEY") ?: return "bad"
        val key = AdoptCrypto.publicKey(der) ?: return "bad"
        val fp = AdoptCrypto.fingerprint(key)
        val a = stored()
        val out = JSONArray()
        for (i in 0 until a.length()) if (a.getJSONObject(i).optString("fp") != fp) out.put(a.getJSONObject(i))
        out.put(JSONObject().put("name", name.take(40)).put("fp", fp).put("der", Base64.encodeToString(der, Base64.NO_WRAP)))
        prefs().edit().putString("keys", out.toString()).apply()
        return null
    }

    @Synchronized
    fun removeKey(fp: String) {
        val a = stored()
        val out = JSONArray()
        for (i in 0 until a.length()) if (a.getJSONObject(i).optString("fp") != fp) out.put(a.getJSONObject(i))
        prefs().edit().putString("keys", out.toString()).apply()
    }

    private fun publicKeys(): List<PublicKey> {
        val a = stored()
        return (0 until a.length()).mapNotNull {
            AdoptCrypto.base64(a.getJSONObject(it).optString("der"))?.let { der -> AdoptCrypto.publicKey(der) }
        }
    }

    // ---------- обмен ----------

    private class Pending(val a: BigInteger, val b: String, val at: Long)

    private val pending = LinkedHashMap<String, Pending>()
    private val begins = ArrayDeque<Long>()

    @Synchronized
    fun begin(devId: String, name: String, app: String): Pair<Int, String> {
        if (publicKeys().isEmpty()) return 403 to "no key"
        val now = android.os.SystemClock.elapsedRealtime()
        while (begins.isNotEmpty() && now - begins.first() > 60_000) begins.removeFirst()
        if (begins.size >= 20) return 429 to "too many requests" // перебор с чужого ПК не должен грузить доску расчётами DH
        begins.addLast(now)
        pending.entries.removeAll { now - it.value.at > NONCE_MS }
        while (pending.size >= 4) pending.remove(pending.keys.first())
        val nonce = HostCrypto.hex(ByteArray(16).also { rnd.nextBytes(it) })
        val a = HostCrypto.newPrivate(rnd)
        val b = HostCrypto.pub(a)
        pending[nonce] = Pending(a, b, now)
        return 200 to JSONObject().put("nonce", nonce).put("B", b).put("dev_id", devId).put("name", name)
            .put("model", Build.MODEL).put("app", app).toString()
    }

    /** POST /h/adopt: проверка подписи ПК, вывод K. Успех - (200, JSON proof) и привязка в HostLink. */
    fun finish(body: String, ip: String, local: String, store: (hostId: String, name: String, key: String, addr: String) -> Unit): Pair<Int, String> {
        val j = try {
            JSONObject(body)
        } catch (_: Exception) {
            return 400 to "bad body"
        }
        val nonce = j.optString("nonce")
        val p = synchronized(this) { pending.remove(nonce) } ?: return 403 to "bad nonce" // одна попытка на nonce
        if (android.os.SystemClock.elapsedRealtime() - p.at > NONCE_MS) return 403 to "bad nonce"
        val hostId = j.optString("host_id")
        val hostName = j.optString("host_name") // входит в подписанную строку: подменить его нельзя
        val port = j.optInt("port", 0)
        val ua = j.optString("A")
        if (!Regex("[0-9A-Za-z_-]{1,64}").matches(hostId) || port !in 1..65535 || !Regex("[0-9a-f]{1,520}").matches(ua) ||
            hostName.length > 60 || hostName.any { it.code < 32 }
        ) return 400 to "bad fields"
        val peer = BigInteger(ua, 16)
        if (!HostCrypto.peerOk(peer)) return 400 to "bad A"
        val t = AdoptCrypto.transcript(nonce, ua, p.b, hostId, hostName, port, local)
        val sig = AdoptCrypto.base64(j.optString("sig")) ?: return 400 to "bad sig"
        val ok = publicKeys().any { AdoptCrypto.verify(it, t, sig) }
        if (!ok) {
            Log.w(TAG, "привязка по ключу отвергнута: подпись не подходит ($ip)")
            return 403 to "bad sig"
        }
        val k = AdoptCrypto.deriveKey(HostCrypto.shared(peer, p.a), t)
        store(hostId, hostName.ifEmpty { ip }, k, "$ip:$port")
        Log.i(TAG, "привязана по ключу к ПК $hostName ($ip)")
        return 200 to JSONObject().put("proof", AdoptCrypto.boardProof(k, t)).toString()
    }
}
