package com.example.board_viewer

import java.io.File

// Сверка привязки по ключу (PROTOCOL.md §5а) с ПК, без Gradle и без Android:
//   kotlinc Sign.kt HostCrypto.kt AdoptCrypto.kt AdoptCheck.kt -include-runtime -d adopt.jar
//   java -jar adopt.jar <папка с test-pub.pem, data.txt, sig.bin>
// K и ответ доски должны совпасть с тем, что печатает lab/boards/host/build/adopt_test.exe без аргументов;
// подпись sig.bin делает adopt_test.exe (закрытый ключ PKCS#8, как у Veyon) - здесь она проверяется кодом доски.
fun main(args: Array<String>) {
    var bad = 0
    fun eq(name: String, got: String, want: String) {
        if (got == want) println("ok   $name") else { bad++; println("FAIL $name\n  got  $got\n  want $want") }
    }
    val t = AdoptCrypto.transcript("00112233445566778899aabbccddeeff", "a1", "b2", "host1", "ПК 604", 8765, "192.168.0.18:8790")
    val k = AdoptCrypto.deriveKey(ByteArray(256) { 7 }, t)
    eq("K как у ПК", k, "d553628d3299d95c15aeab5c8cd678af78da0e69fc66a7efe903b8a43bd579fe")
    eq("ответ доски как у ПК", AdoptCrypto.boardProof(k, t), "712c7c7d852c4fe2ad95795d90a04742eff2fa2840ef45a16eaec171b376a75d")
    eq("base64", String(AdoptCrypto.base64("0J/RgNC40LzQtdGA")!!, Charsets.UTF_8), "Пример")

    if (args.isNotEmpty()) {
        val dir = File(args[0])
        val key = AdoptCrypto.publicKey(AdoptCrypto.pemBody(File(dir, "test-pub.pem").readText(), "PUBLIC KEY")!!)!!
        val data = File(dir, "data.txt").readText(Charsets.UTF_8)
        val sig = File(dir, "sig.bin").readBytes()
        eq("подпись ПК принята", AdoptCrypto.verify(key, data, sig).toString(), "true")
        eq("чужие данные отвергнуты", AdoptCrypto.verify(key, data + "x", sig).toString(), "false")
        eq("закрытый ключ не принимается за открытый", (AdoptCrypto.pemBody(File(dir, "test-priv.pem").readText(), "PUBLIC KEY") == null).toString(), "true")
    }
    if (bad > 0) {
        println("ошибок: $bad")
        kotlin.system.exitProcess(1)
    }
    println("всё сошлось")
}
