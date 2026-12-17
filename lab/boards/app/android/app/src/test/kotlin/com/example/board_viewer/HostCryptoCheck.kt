package com.example.board_viewer

import java.io.File
import java.math.BigInteger

// Проверка HostCrypto на docs/protocol-vectors.json. Без Gradle и без Android:
//   kotlinc Sign.kt HostCrypto.kt HostCryptoCheck.kt -include-runtime -d check.jar && java -jar check.jar <корень репозитория>
fun main(args: Array<String>) {
    val root = File(args.getOrElse(0) { "." })
    val text = File(root, "docs/protocol-vectors.json").readText()
    // вектора - плоский JSON из строк; req_params разбираем отдельно
    fun v(k: String) = Regex("\"$k\":\\s*\"((?:[^\"\\\\]|\\\\.)*)\"").find(text)!!.groupValues[1].replace("\\n", "\n")
    var bad = 0
    fun eq(name: String, got: String, want: String) {
        if (got == want) println("ok   $name") else { bad++; println("FAIL $name\n  got  $got\n  want $want") }
    }
    val prime = File(root, "docs/dh-prime.hex").readText().trim()
    eq("prime", HostCrypto.P.toString(16), prime)

    val a = BigInteger(v("a_hex"), 16)
    val b = BigInteger(v("b_hex"), 16)
    eq("A", HostCrypto.pub(a), v("A"))
    eq("B", HostCrypto.pub(b), v("B"))
    val s = HostCrypto.shared(BigInteger(v("B"), 16), a)
    eq("shared sha256", HostCrypto.hex(HostCrypto.sha256(s)), v("shared_sha256"))
    eq("shared обе стороны", HostCrypto.hex(HostCrypto.shared(BigInteger(v("A"), 16), b)), HostCrypto.hex(s))
    val t = HostCrypto.transcript(v("pair_id"), v("nh"), v("A"), v("B"))
    eq("T", t, v("T"))
    val mk = HostCrypto.mk(s, v("code"), t)
    eq("mk", HostCrypto.hex(mk), v("mk"))
    eq("proof", HostCrypto.proof(mk, t), v("proof_board"))
    eq("K из ct и tag", HostCrypto.openKey(mk, t, v("ct"), v("tag"), v("host_id")) ?: "null", v("K"))
    eq("плохой tag", HostCrypto.openKey(mk, t, v("ct"), "0".repeat(64), v("host_id")) ?: "null", "null")
    eq("чужой host_id", HostCrypto.openKey(mk, t, v("ct"), v("tag"), "other") ?: "null", "null")
    eq("верх. регистр tag", HostCrypto.openKey(mk, t, v("ct"), v("tag").uppercase(), v("host_id")) ?: "null", v("K"))

    // SAS (§5 п.4а, v1.2): ключ - mk, не S
    eq("sas", HostCrypto.sas(mk, t), v("sas"))
    eq("sas обе стороны", HostCrypto.sas(HostCrypto.mk(HostCrypto.shared(BigInteger(v("A"), 16), b), v("code"), t), t), v("sas"))

    // Взаимная проверка (§2а): x от ПК доске и от доски ПК
    eq("resp_host_x", HostCrypto.proveX(v("K"), "host", v("resp_c"), v("resp_a")), v("resp_host_x"))
    eq("resp_board_x", HostCrypto.proveX(v("K"), "board", v("resp_c"), v("resp_a")), v("resp_board_x"))
    eq("x верный", HostCrypto.xOk(v("K"), "host", v("resp_c"), v("resp_a"), v("resp_host_x")).toString(), "true")
    eq("x верх. регистр", HostCrypto.xOk(v("K"), "host", v("resp_c"), v("resp_a"), v("resp_host_x").uppercase()).toString(), "true")
    eq("x отсутствует (старый ПК)", HostCrypto.xOk(v("K"), "host", v("resp_c"), v("resp_a"), null).toString(), "false")
    eq("x пустой", HostCrypto.xOk(v("K"), "host", v("resp_c"), v("resp_a"), "").toString(), "false")
    eq("x от board вместо host", HostCrypto.xOk(v("K"), "host", v("resp_c"), v("resp_a"), v("resp_board_x")).toString(), "false")
    eq("x другой a", HostCrypto.xOk(v("K"), "host", v("resp_c"), "192.168.1.6:8765", v("resp_host_x")).toString(), "false")
    eq("x другой c", HostCrypto.xOk(v("K"), "host", "cd".repeat(16), v("resp_a"), v("resp_host_x")).toString(), "false")
    eq("x другой K", HostCrypto.xOk("ff".repeat(32), "host", v("resp_c"), v("resp_a"), v("resp_host_x")).toString(), "false")

    val p = mapOf("d" to "dev1", "n" to "1700000000000000")
    eq("canon", Sign.canon(v("req_path"), p), v("req_canon"))
    eq("подпись запроса", HostCrypto.sign(v("K"), v("req_path"), p)["s"]!!, v("req_sig"))
    // H1: a=<адрес Host> входит в canon и в подпись; другой адрес даёт другую подпись, и пересланный запрос не пройдёт
    val pa = p + ("a" to "192.168.0.5:8765")
    val sa = HostCrypto.sign(v("K"), v("req_path"), pa)
    eq("canon с a", Sign.canon("/stream", pa), "/stream\na=192.168.0.5:8765&d=dev1&n=1700000000000000")
    eq("a меняет подпись", (sa["s"] != HostCrypto.sign(v("K"), v("req_path"), p)["s"]).toString(), "true")
    eq("другой a - другая подпись", (sa["s"] != HostCrypto.sign(v("K"), v("req_path"), p + ("a" to "10.0.0.9:8765"))["s"]).toString(), "true")
    eq("a в query", HostCrypto.query(sa).contains("a=192.168.0.5%3A8765").toString(), "true")
    eq("peerOk 1", HostCrypto.peerOk(BigInteger.ONE).toString(), "false")
    eq("peerOk p-1", HostCrypto.peerOk(HostCrypto.P - BigInteger.ONE).toString(), "false")
    eq("peerOk B", HostCrypto.peerOk(BigInteger(v("B"), 16)).toString(), "true")
    eq("query", HostCrypto.query(mapOf("name" to "а б+в.txt", "n" to "1")), "name=%D0%B0%20%D0%B1%2B%D0%B2.txt&n=1")

    eq("safeName путь", HostCrypto.safeName("..\\..\\Windows/system32/evil.dll"), "evil.dll")
    eq("safeName символы", HostCrypto.safeName("a<b>c:d\"e|f?g*.txt"), "abcdefg.txt")
    eq("safeName CON", HostCrypto.safeName("con.txt"), "_con.txt")
    eq("safeName пусто", HostCrypto.safeName(" . "), "file")
    eq("safeName скрытый", HostCrypto.safeName(".bashrc"), "bashrc")
    eq("safeName длинное", HostCrypto.safeName("x".repeat(300) + ".pdf").length.toString(), "120")

    // Guard на номерах: повтор и устаревший номер отвергаются
    val g = Sign.Guard(0)
    eq("guard новый", g.accept(1_000_000_000).toString(), "true")
    eq("guard повтор", g.accept(1_000_000_000).toString(), "false")
    eq("guard старый", g.accept(1_000_000_000 - Sign.WINDOW).toString(), "false")
    eq("guard в окне", g.accept(999_999_999).toString(), "true")

    // M4: после перезапуска (Guard из сохранённого maxN) номера не выше maxN отвергаются, новее - принимаются, повтор - нет
    val g2 = Sign.Guard(5_000_000_000)
    eq("guard2 равный maxN", g2.accept(5_000_000_000).toString(), "false")
    eq("guard2 в окне, но <= maxN", g2.accept(5_000_000_000 - 1000).toString(), "false")
    eq("guard2 новее", g2.accept(5_000_000_001).toString(), "true")
    eq("guard2 повтор", g2.accept(5_000_000_001).toString(), "false")
    eq("guard2 старее после нового", g2.accept(5_000_000_000 - 1).toString(), "false")

    println(if (bad == 0) "ВСЕ ПРОВЕРКИ ПРОШЛИ" else "ОШИБОК: $bad")
    if (bad != 0) System.exit(1)
}
