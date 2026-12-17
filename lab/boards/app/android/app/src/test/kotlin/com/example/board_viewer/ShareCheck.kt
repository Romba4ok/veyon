package com.example.board_viewer

// Проверка ShareLogic без Gradle и без Android:
//   kotlinc ShareLogic.kt ShareCheck.kt -include-runtime -d share.jar && java -jar share.jar
fun main() {
    var bad = 0
    fun eq(name: String, got: Any?, want: Any?) {
        if (got == want) println("ok   $name") else { bad++; println("FAIL $name\n  got  $got\n  want $want") }
    }
    // разбор ответов ПК (docs/PROTOCOL.md §2, §6)
    eq("200", ShareLogic.errorCode(200, "{\"ok\":true}"), "ok")
    eq("сеть", ShareLogic.errorCode(0, ""), "net")
    eq("413", ShareLogic.errorCode(413, "too large"), "too_large")
    eq("507", ShareLogic.errorCode(507, "no space"), "no_space")
    eq("422", ShareLogic.errorCode(422, "bad sha"), "bad_sha")
    eq("429", ShareLogic.errorCode(429, ""), "limit")
    eq("нет права", ShareLogic.errorCode(403, "no permission: files_put"), "perm")
    eq("blocked", ShareLogic.errorCode(403, "blocked"), "blocked")
    eq("expired", ShareLogic.errorCode(403, "expired"), "expired")
    eq("revoked", ShareLogic.errorCode(403, "revoked"), "revoked")
    eq("unknown device", ShareLogic.errorCode(403, "unknown device"), "revoked")
    eq("подпись", ShareLogic.errorCode(403, "bad sig"), "sig")
    eq("400", ShareLogic.errorCode(400, "size mismatch"), "bad_request")
    eq("500", ShareLogic.errorCode(500, ""), "other")

    // ограничение скорости: 1000 Б/с, куски по 500 Б, часы стоят -> каждый следующий кусок ждёт
    val th = ShareLogic.Throttle(1000)
    eq("первый кусок", th.delay(0, 500), 500L)
    eq("второй кусок сразу", th.delay(0, 500), 1000L)
    eq("прошло время - ждать меньше", th.delay(900, 500), 600L) // 1500 Б к моменту 900 мс: должно быть 1500 мс
    eq("новое окно", th.delay(2000, 100), 100L)
    eq("не отстаёт - не ждём", ShareLogic.Throttle(1_000_000).delay(0, 10).let { it <= 1 }, true)

    // история: лишнее выбрасывается из старых законченных, идущие не трогаются
    val l = listOf("send1", "done1", "done2", "send2", "done3")
    val done = { s: String -> s.startsWith("done") }
    eq("не больше лимита", ShareLogic.trim(l, 5, done), l)
    eq("обрезка", ShareLogic.trim(l, 3, done), listOf("send1", "done1", "send2"))
    eq("идущие не теряются", ShareLogic.trim(l, 1, done), listOf("send1", "send2"))

    if (bad > 0) { println("$bad ошибок"); System.exit(1) } else println("все проверки прошли")
}
