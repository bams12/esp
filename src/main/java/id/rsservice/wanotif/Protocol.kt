package id.rsservice.wanotif

import java.util.Locale
import java.util.UUID

/**
 * Protokol disesuaikan dengan firmware WA-NOTIF v7 (C3 + OLED).
 * Setiap perintah dikirim SATU KALI tulis ke karakteristik ...0002, TANPA newline, maks 199 byte.
 * Balasan ESP datang di ...0003 (notify) dipotong 20 byte tanpa newline -> BleManager menyatukan.
 */
object Protocol {
    val SERVICE: UUID = UUID.fromString("6e400001-b5a3-f393-e0a9-e50e24dcca9e")
    val RX: UUID = UUID.fromString("6e400002-b5a3-f393-e0a9-e50e24dcca9e")   // HP -> ESP (write)
    val TX: UUID = UUID.fromString("6e400003-b5a3-f393-e0a9-e50e24dcca9e")   // ESP -> HP (notify)
    val CCCD: UUID = UUID.fromString("00002902-0000-1000-8000-00805f9b34fb")
    const val DEVICE_NAME = "WA-NOTIF"

    /** ASCII saja (firmware membuang non-ASCII), '|' dibuang, spasi aneh (NBSP dll) jadi spasi. */
    fun clean(s: String, max: Int): String {
        val sb = StringBuilder()
        for (ch in s) {
            when {
                ch.code in 32..126 && ch != '|' -> sb.append(ch)
                ch == '\u00A0' || ch == '\u202F' || ch == '\u2009' || ch == '\u2007' || Character.isWhitespace(ch) -> sb.append(' ')
                ch == '·' || ch == '•' -> sb.append('-')
            }
        }
        return sb.toString().replace(Regex(" +"), " ").trim().take(max)
    }

    private fun cut(s: String) = if (s.length > 199) s.take(199) else s
    private fun f1(v: Float) = String.format(Locale.US, "%.1f", v)
    private fun f2(v: Float) = String.format(Locale.US, "%.2f", v)

    // --- notifikasi ---
    fun wa(name: String, body: String) = cut("WA|${clean(name, 24)}|${clean(body, 150)}")
    fun waClear() = "WA_CLEAR"

    // Panggilan HP ditampilkan lewat popup WA (firmware belum punya tipe CALL)
    fun callIn(name: String) = wa("Panggilan masuk", name)
    fun callMissed(name: String) = wa("Tak terjawab", name)
    fun callOut() = wa("Memanggil", "Panggilan keluar")
    fun callAnswered() = waClear()
    fun callEnd() = waClear()
    fun waCall(name: String) = wa("Panggilan WA", name)

    // --- Maps ---
    fun maps(title: String, text: String, sub: String) =
        cut("MAPS|${clean(title, 60)}|${clean(text, 80)}|${clean(sub, 40)}")
    fun mapsEnd() = "MAPS_END"
    fun mapsIcon(idx: Int, hex: String) = "MAPSICON|$idx|8|$hex"

    // --- GPS HP: GPS|kmh|trip_m|akurasi_m|satelit|cn0 ---
    fun gps(kmh: Int, tripM: Long, acc: Int, sats: Int, cn0: Int) = "GPS|$kmh|$tripM|$acc|$sats|$cn0"

    // --- pengaturan & kalibrasi ---
    fun cfgSet(mode: Int, waS: Int, mapsS: Int) = "CFG|SET|$mode|$waS|$mapsS"
    fun cfgGet() = "CFG|GET"
    fun calStatus() = "CAL|STATUS"
    fun calVolt(actual: Float) = "CAL|VOLT|${f2(actual)}"
    fun calVReset() = "CAL|VRESET"
    fun calTest(v: Float, t: Float) = "CAL|TEST|${f1(v)}|${t.toInt()}"
    fun calTestOff() = "CAL|TESTOFF"
    fun tripReset() = "CAL|TRIPRESET"

    // --- sensor suhu universal (firmware v9) ---
    fun calTemp(actual: Float) = "CAL|TEMP|${f1(actual)}"
    fun sensGet() = "SENS|GET"
    fun sensType(t: Int) = "SENS|TYPE|$t"
    fun sensNtc(rpu: String, r0: String, beta: String) = "SENS|NTC|${clean(rpu, 8)}|${clean(r0, 8)}|${clean(beta, 6)}"
    fun sensSwitch(activeLow: Boolean, minOnS: String, offDelayS: String) =
        "SENS|SW|${if (activeLow) 1 else 0}|${clean(minOnS, 4)}|${clean(offDelayS, 4)}"
    fun calNtcPoint(n: Int, actual: Float) = "CAL|NTCP$n|${f1(actual)}"
    fun fan(en: Boolean, on: Int, off: Int) = "FAN|${if (en) 1 else 0}|$on|$off"
}
