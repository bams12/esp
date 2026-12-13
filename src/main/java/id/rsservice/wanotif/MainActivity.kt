package id.rsservice.wanotif

import android.Manifest
import android.content.Context
import android.content.Intent
import android.content.pm.PackageManager
import android.net.Uri
import android.os.Build
import android.os.Bundle
import android.os.PowerManager
import android.provider.Settings
import androidx.activity.ComponentActivity
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.compose.setContent
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.Bluetooth
import androidx.compose.material.icons.filled.BluetoothConnected
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.text.input.KeyboardType
import androidx.compose.ui.unit.dp
import androidx.core.app.NotificationManagerCompat
import androidx.core.content.ContextCompat

class MainActivity : ComponentActivity() {
    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        AppState.init(applicationContext)
        BleManager.init(applicationContext)
        setContent { MaterialTheme(colorScheme = darkColorScheme()) { Surface { AppScreen() } } }
        if (hasCorePerms(this)) startBridge(this)
    }

    override fun onResume() { super.onResume(); AppState.resumeTick++ }
}

fun requiredPerms(): Array<String> {
    val l = mutableListOf(
        Manifest.permission.ACCESS_FINE_LOCATION, Manifest.permission.READ_PHONE_STATE,
        Manifest.permission.READ_CALL_LOG, Manifest.permission.READ_CONTACTS
    )
    if (Build.VERSION.SDK_INT >= 31) { l += Manifest.permission.BLUETOOTH_SCAN; l += Manifest.permission.BLUETOOTH_CONNECT }
    if (Build.VERSION.SDK_INT >= 33) l += Manifest.permission.POST_NOTIFICATIONS
    return l.toTypedArray()
}

// Koneksi BLE dan GPS tidak boleh bergantung pada izin telepon/riwayat panggilan/kontak.
fun hasCorePerms(c: Context): Boolean {
    val required = mutableListOf(Manifest.permission.ACCESS_FINE_LOCATION)
    if (Build.VERSION.SDK_INT >= 31) {
        required += Manifest.permission.BLUETOOTH_SCAN
        required += Manifest.permission.BLUETOOTH_CONNECT
    }
    return required.all { ContextCompat.checkSelfPermission(c, it) == PackageManager.PERMISSION_GRANTED }
}

fun startBridge(c: Context) = ContextCompat.startForegroundService(c, Intent(c, BridgeService::class.java))

@OptIn(ExperimentalMaterial3Api::class)
@Composable
fun AppScreen() {
    val ctx = LocalContext.current
    AppState.resumeTick // recompose saat kembali dari pengaturan sistem
    var showPair by remember { mutableStateOf(false) }

    val permLauncher = rememberLauncherForActivityResult(ActivityResultContracts.RequestMultiplePermissions()) {
        if (hasCorePerms(ctx)) startBridge(ctx)
        if (showPair) BleManager.startScan()
    }

    Scaffold(topBar = {
        TopAppBar(
            title = {
                Column {
                    Text("WA-NOTIF ESP32")
                    Text(AppState.status, style = MaterialTheme.typography.labelSmall)
                }
            },
            actions = {
                IconButton(onClick = {
                    showPair = true
                    if (hasCorePerms(ctx)) BleManager.startScan() else permLauncher.launch(requiredPerms())
                }) {
                    Icon(if (AppState.connected) Icons.Default.BluetoothConnected else Icons.Default.Bluetooth, "Pairing")
                }
            }
        )
    }) { pad ->
        LazyColumn(Modifier.padding(pad).padding(horizontal = 12.dp), verticalArrangement = Arrangement.spacedBy(10.dp)) {
            item { Spacer(Modifier.height(2.dp)) }
            item { PermissionCard(ctx) { permLauncher.launch(requiredPerms()) } }
            item { BatteryCard(ctx) }
            item { ModeCard() }
            item { DurationCard() }
            item { VoltCard() }
            item { SensorCard() }
            item { TempCard() }
            item { FanCard() }
            item { GpsCard() }
            item { TestCard() }
            item { Spacer(Modifier.height(24.dp)) }
        }
    }

    if (showPair) PairDialog(onClose = { BleManager.stopScan(); showPair = false })
}

@Composable
fun CardBox(title: String, content: @Composable ColumnScope.() -> Unit) {
    Card(Modifier.fillMaxWidth()) {
        Column(Modifier.padding(14.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
            Text(title, style = MaterialTheme.typography.titleMedium)
            content()
        }
    }
}

@Composable
fun PermissionCard(ctx: Context, requestRuntime: () -> Unit) {
    val listenerOk = NotificationManagerCompat.getEnabledListenerPackages(ctx).contains(ctx.packageName)
    val runtimeOk = hasCorePerms(ctx)
    CardBox("2. Izin notifikasi & akses") {
        Text(if (listenerOk) "Akses notifikasi (WA & Maps): AKTIF ✓" else "Akses notifikasi (WA & Maps): BELUM aktif")
        if (!listenerOk) Button(onClick = { ctx.startActivity(Intent(Settings.ACTION_NOTIFICATION_LISTENER_SETTINGS)) }) { Text("Buka pengaturan akses notifikasi") }
        Text(if (runtimeOk) "Izin wajib Bluetooth & lokasi: LENGKAP ✓" else "Izin wajib Bluetooth / lokasi: BELUM lengkap")
        Text("Izin telepon dan kontak hanya untuk fitur identifikasi panggilan; tidak mengunci koneksi ESP atau navigasi.", style = MaterialTheme.typography.labelSmall)
        if (!runtimeOk) Button(onClick = requestRuntime) { Text("Beri izin") }
    }
}

@Composable
fun BatteryCard(ctx: Context) {
    val pm = ctx.getSystemService(PowerManager::class.java)
    val ok = pm.isIgnoringBatteryOptimizations(ctx.packageName)
    CardBox("3. Bebas penghemat baterai") {
        Text(if (ok) "Aplikasi dikecualikan dari penghemat baterai ✓" else "Belum dikecualikan — koneksi ke ESP bisa putus saat layar mati")
        if (!ok) Button(onClick = {
            ctx.startActivity(Intent(Settings.ACTION_REQUEST_IGNORE_BATTERY_OPTIMIZATIONS, Uri.parse("package:${ctx.packageName}")))
        }) { Text("Izinkan berjalan di latar belakang") }
    }
}

@Composable
fun ModeCard() {
    fun pick(m: Int) { AppState.displayMode = m; AppState.save(); AppState.sendCfg() }
    CardBox("4. Mode tampilan layar ESP") {
        listOf(0 to "Speedometer", 1 to "Navigasi Google Maps (layar penuh)", 2 to "Perbandingan GPS (HP vs NEO-6M)").forEach { (m, label) ->
            Row(Modifier.fillMaxWidth().clickable { pick(m) }, verticalAlignment = Alignment.CenterVertically) {
                RadioButton(selected = AppState.displayMode == m, onClick = { pick(m) })
                Text(label)
            }
        }
    }
}

@Composable
fun DurationCard() {
    CardBox("Lama tampil popup") {
        Text("Notif WhatsApp: ${AppState.waDur} detik")
        Slider(value = AppState.waDur.toFloat(), onValueChange = { AppState.waDur = it.toInt() },
            valueRange = 2f..60f, steps = 57,
            onValueChangeFinished = { AppState.save(); AppState.sendCfg() })
        Text("Petunjuk Maps (popup): ${AppState.navDur} detik")
        Slider(value = AppState.navDur.toFloat(), onValueChange = { AppState.navDur = it.toInt() },
            valueRange = 2f..60f, steps = 57,
            onValueChangeFinished = { AppState.save(); AppState.sendCfg() })
    }
}

@Composable
fun VoltCard() {
    var input by remember { mutableStateOf("") }
    CardBox("Kalibrasi Volt") {
        Text("Ukur aki dengan multimeter, ketik angkanya (5–20 V), tekan Kalibrasi. Faktor dihitung & disimpan di ESP.")
        OutlinedTextField(
            value = input, onValueChange = { input = it.replace(',', '.') },
            label = { Text("Voltase multimeter (V)") },
            keyboardOptions = androidx.compose.foundation.text.KeyboardOptions(keyboardType = KeyboardType.Decimal),
            singleLine = true, modifier = Modifier.fillMaxWidth()
        )
        Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
            Button(enabled = AppState.connected && input.toFloatOrNull() != null, onClick = {
                BleManager.send(Protocol.calVolt(input.toFloat())); input = ""
            }) { Text("Kalibrasi") }
            OutlinedButton(enabled = AppState.connected, onClick = { BleManager.send(Protocol.calVReset()) }) { Text("Reset") }
            OutlinedButton(enabled = AppState.connected, onClick = { BleManager.send(Protocol.calStatus()) }) { Text("Status") }
        }
        Text("Balasan ESP: ${AppState.lastReply}", style = MaterialTheme.typography.labelMedium)
    }
}

@Composable
fun SensorCard() {
    var type by remember { mutableIntStateOf(0) }          // 0 NTC, 1 saklar
    var rpu by remember { mutableStateOf("10000") }
    var r0 by remember { mutableStateOf("10000") }
    var beta by remember { mutableStateOf("3950") }
    var actual by remember { mutableStateOf("") }
    var swLow by remember { mutableStateOf(true) }
    var minOn by remember { mutableStateOf("30") }
    var offD by remember { mutableStateOf("15") }
    val dec = androidx.compose.foundation.text.KeyboardOptions(keyboardType = KeyboardType.Decimal)

    CardBox("Sensor suhu (universal)") {
        listOf(0 to "Sender resistif NTC (Ninja, blok mesin 2 tak, probe)", 1 to "Saklar on/off (Jupiter MX)").forEach { (t, label) ->
            Row(Modifier.fillMaxWidth().clickable { type = t; BleManager.send(Protocol.sensType(t)) }, verticalAlignment = Alignment.CenterVertically) {
                RadioButton(selected = type == t, onClick = { type = t; BleManager.send(Protocol.sensType(t)) })
                Text(label)
            }
        }
        if (type == 0) {
            Text("Rpu = resistor pull-up ke 3V3 (10000 untuk NTC 10K, 1000 untuk sender resistansi rendah). Kalau data sender tidak diketahui, pakai kalibrasi 2 titik.",
                style = MaterialTheme.typography.labelMedium)
            OutlinedTextField(rpu, { rpu = it }, label = { Text("Rpu (ohm)") }, keyboardOptions = dec, singleLine = true, modifier = Modifier.fillMaxWidth())
            OutlinedTextField(r0, { r0 = it }, label = { Text("R sender pada 25 °C (ohm)") }, keyboardOptions = dec, singleLine = true, modifier = Modifier.fillMaxWidth())
            OutlinedTextField(beta, { beta = it }, label = { Text("Beta") }, keyboardOptions = dec, singleLine = true, modifier = Modifier.fillMaxWidth())
            Button(enabled = AppState.connected, onClick = { BleManager.send(Protocol.sensNtc(rpu, r0, beta)) }) { Text("Simpan parameter NTC") }
            HorizontalDivider()
            Text("Kalibrasi 2 titik: ukur suhu sender dengan termometer pada 2 suhu berbeda (selisih ≥ 15 °C, mis. suhu ruang lalu air panas). Tunggu pembacaan stabil sebelum menekan tombol.",
                style = MaterialTheme.typography.labelMedium)
            OutlinedTextField(actual, { actual = it.replace(',', '.') }, label = { Text("Suhu sebenarnya (°C)") }, keyboardOptions = dec, singleLine = true, modifier = Modifier.fillMaxWidth())
            Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                Button(enabled = AppState.connected && actual.toFloatOrNull() != null, onClick = { BleManager.send(Protocol.calNtcPoint(1, actual.toFloat())) }) { Text("Titik 1") }
                Button(enabled = AppState.connected && actual.toFloatOrNull() != null, onClick = { BleManager.send(Protocol.calNtcPoint(2, actual.toFloat())) }) { Text("Titik 2") }
            }
        } else {
            Text("Satu kaki saklar ke GPIO4, kaki lain ke bodi/GND. Kipas menyala saat saklar panas, minimal sekian detik, dan mati sekian detik setelah saklar dingin.",
                style = MaterialTheme.typography.labelMedium)
            Row(verticalAlignment = Alignment.CenterVertically) {
                Switch(checked = swLow, onCheckedChange = { swLow = it })
                Spacer(Modifier.width(10.dp))
                Text(if (swLow) "Saklar menutup ke GND saat panas" else "Saklar membuka saat panas (kebalikan)")
            }
            OutlinedTextField(minOn, { minOn = it }, label = { Text("Kipas minimal nyala (detik)") }, keyboardOptions = androidx.compose.foundation.text.KeyboardOptions(keyboardType = KeyboardType.Number), singleLine = true, modifier = Modifier.fillMaxWidth())
            OutlinedTextField(offD, { offD = it }, label = { Text("Tunda mati setelah dingin (detik)") }, keyboardOptions = androidx.compose.foundation.text.KeyboardOptions(keyboardType = KeyboardType.Number), singleLine = true, modifier = Modifier.fillMaxWidth())
            Button(enabled = AppState.connected, onClick = { BleManager.send(Protocol.sensSwitch(swLow, minOn, offD)) }) { Text("Simpan pengaturan saklar") }
        }
        OutlinedButton(enabled = AppState.connected, onClick = { BleManager.send(Protocol.sensGet()) }) { Text("Baca status sensor") }
        Text("Balasan ESP: ${AppState.lastReply}", style = MaterialTheme.typography.labelMedium)
    }
}

@Composable
fun TempCard() {
    var input by remember { mutableStateOf("") }
    CardBox("Kalibrasi Temperatur (offset, tipe NTC)") {
        Text("Koreksi offset satu titik (untuk sender NTC). Kalau suhu meleset jauh, pakai kalibrasi 2 titik di kartu Sensor suhu.",
            style = MaterialTheme.typography.labelMedium)
        OutlinedTextField(
            value = input, onValueChange = { input = it.replace(',', '.') },
            label = { Text("Suhu sebenarnya (°C)") },
            keyboardOptions = androidx.compose.foundation.text.KeyboardOptions(keyboardType = KeyboardType.Decimal),
            singleLine = true, modifier = Modifier.fillMaxWidth()
        )
        Button(enabled = AppState.connected && input.toFloatOrNull() != null, onClick = {
            BleManager.send(Protocol.calTemp(input.toFloat())); input = ""
        }) { Text("Kalibrasi suhu") }
    }
}

@Composable
fun FanCard() {
    fun push() { AppState.save(); BleManager.send(Protocol.fan(AppState.fanEnabled, AppState.fanOn, AppState.fanOff)) }
    CardBox("Relay kipas pendingin") {
        Row(verticalAlignment = Alignment.CenterVertically) {
            Switch(checked = AppState.fanEnabled, onCheckedChange = { AppState.fanEnabled = it; push() })
            Spacer(Modifier.width(10.dp))
            Text(if (AppState.fanEnabled) "Aktif" else "Nonaktif")
        }
        Text("Nyala di ≥ ${AppState.fanOn} °C")
        Slider(value = AppState.fanOn.toFloat(), valueRange = 50f..250f,
            onValueChange = { AppState.fanOn = it.toInt(); if (AppState.fanOff > AppState.fanOn - 2) AppState.fanOff = AppState.fanOn - 2 },
            onValueChangeFinished = { push() })
        Text("Mati di ≤ ${AppState.fanOff} °C")
        Slider(value = AppState.fanOff.toFloat(), valueRange = 40f..248f,
            onValueChange = { AppState.fanOff = minOf(it.toInt(), AppState.fanOn - 2) },
            onValueChangeFinished = { push() })
    }
}

@Composable
fun GpsCard() {
    CardBox("GPS HP → dikirim ke ESP") {
        if (!AppState.gpsEnabled) Text("GPS HP mati — nyalakan Lokasi")
        Text(if (AppState.gpsFix) "FIX ✓ (data dikirim ke ESP)" else "NO FIX (tidak dikirim)")
        Text("Satelit dipakai / terlihat: ${AppState.gpsUsed} / ${AppState.gpsVisible}")
        Text("Sinyal rata-rata: %.0f dB-Hz".format(AppState.gpsSnr))
        LinearProgressIndicator(progress = { (AppState.gpsSnr / 50f).coerceIn(0f, 1f) }, modifier = Modifier.fillMaxWidth())
        Text("Kecepatan: %.0f km/h   Akurasi: %.0f m".format(AppState.gpsSpeed, AppState.gpsAcc))
        Text("Trip HP: %.1f km".format(AppState.tripM / 1000.0))
        OutlinedButton(onClick = { AppState.tripM = 0.0; AppState.save(); BleManager.send(Protocol.tripReset()) }) { Text("Nol-kan trip (HP & ESP)") }
    }
}

@Composable
fun TestCard() {
    CardBox("Tes aplikasi ↔ ESP32") {
        Button(onClick = { BleManager.test() }, modifier = Modifier.fillMaxWidth()) { Text("Tes koneksi") }
        if (AppState.testResult.isNotBlank()) Text(AppState.testResult)
        Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
            OutlinedButton(onClick = { BleManager.send(Protocol.wa("Tes WA", "Halo dari aplikasi")) }) { Text("Contoh WA") }
            OutlinedButton(onClick = { BleManager.send(Protocol.maps("300 m", "Belok kanan ke Jl. Contoh", "10 mnt - 3,2 km")) }) { Text("Contoh Maps") }
        }
        Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
            OutlinedButton(onClick = { BleManager.send(Protocol.mapsEnd()) }) { Text("Akhiri Maps") }
            OutlinedButton(onClick = { BleManager.send(Protocol.calTest(13.8f, 28f)) }) { Text("Uji 13.8V/28C") }
            OutlinedButton(onClick = { BleManager.send(Protocol.calTestOff()) }) { Text("Normal") }
        }
    }
}

@Composable
fun PairDialog(onClose: () -> Unit) {
    AlertDialog(
        onDismissRequest = onClose,
        title = { Text("Pairing ESP32 (BLE)") },
        text = {
            Column {
                Text(if (AppState.deviceAddress.isBlank()) "Belum ada perangkat tersimpan" else "Tersimpan: ${AppState.deviceName} (${AppState.deviceAddress})",
                    style = MaterialTheme.typography.labelMedium)
                if (BleManager.scanning) LinearProgressIndicator(Modifier.fillMaxWidth().padding(vertical = 6.dp))
                LazyColumn(Modifier.heightIn(max = 280.dp)) {
                    items(BleManager.results.sortedByDescending { it.rssi }) { d ->
                        Column(Modifier.fillMaxWidth().clickable {
                            AppState.deviceName = d.name; AppState.deviceAddress = d.address; AppState.save()
                            BleManager.connect(d.address); onClose()
                        }.padding(vertical = 8.dp)) {
                            Text(d.name); Text("${d.address}  •  ${d.rssi} dBm", style = MaterialTheme.typography.labelSmall)
                        }
                        HorizontalDivider()
                    }
                }
            }
        },
        confirmButton = { TextButton(onClick = { BleManager.startScan() }) { Text("Scan ulang") } },
        dismissButton = {
            Row {
                TextButton(onClick = { BleManager.disconnect(true) }) { Text("Putus & lupakan") }
                TextButton(onClick = onClose) { Text("Tutup") }
            }
        }
    )
}
