package id.rsservice.wanotif

import android.content.Context
import android.content.SharedPreferences
import androidx.compose.runtime.*

object AppState {
    private lateinit var prefs: SharedPreferences
    private var loaded = false

    var connected by mutableStateOf(false)
    var status by mutableStateOf("Belum terhubung")
    var deviceName by mutableStateOf("")
    var deviceAddress by mutableStateOf("")

    // sinkron dengan ESP (ESP adalah sumber kebenaran; dibaca lewat CFG|GET saat tersambung)
    var displayMode by mutableIntStateOf(0)       // 0 speedometer, 1 navigasi penuh, 2 perbandingan GPS
    var waDur by mutableIntStateOf(10)            // detik, 2..60
    var navDur by mutableIntStateOf(10)           // detik, 2..60

    // lokal (firmware belum mendukung)
    var fanEnabled by mutableStateOf(false)
    var fanOn by mutableIntStateOf(95)
    var fanOff by mutableIntStateOf(88)

    var lastReply by mutableStateOf("—")

    // GPS HP
    var gpsEnabled by mutableStateOf(true)
    var gpsFix by mutableStateOf(false)
    var gpsUsed by mutableIntStateOf(0)
    var gpsVisible by mutableIntStateOf(0)
    var gpsSnr by mutableFloatStateOf(0f)
    var gpsSpeed by mutableFloatStateOf(0f)
    var gpsAcc by mutableFloatStateOf(0f)
    var tripM by mutableDoubleStateOf(0.0)

    var testResult by mutableStateOf("")
    var resumeTick by mutableIntStateOf(0)

    fun init(ctx: Context) {
        if (loaded) return
        prefs = ctx.getSharedPreferences("wanotif", Context.MODE_PRIVATE)
        deviceName = prefs.getString("devName", "") ?: ""
        deviceAddress = prefs.getString("devAddr", "") ?: ""
        displayMode = prefs.getInt("mode", 0)
        waDur = prefs.getInt("waDur", 10)
        navDur = prefs.getInt("navDur", 10)
        fanEnabled = prefs.getBoolean("fanEn", false)
        fanOn = prefs.getInt("fanOn", 95)
        fanOff = prefs.getInt("fanOff", 88)
        tripM = prefs.getFloat("tripM", 0f).toDouble()
        loaded = true
    }

    fun save() {
        prefs.edit()
            .putString("devName", deviceName).putString("devAddr", deviceAddress)
            .putInt("mode", displayMode).putInt("waDur", waDur).putInt("navDur", navDur)
            .putBoolean("fanEn", fanEnabled).putInt("fanOn", fanOn).putInt("fanOff", fanOff)
            .putFloat("tripM", tripM.toFloat())
            .apply()
    }

    fun sendCfg() = BleManager.send(Protocol.cfgSet(displayMode, waDur, navDur))
}
