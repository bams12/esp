package id.rsservice.wanotif

import android.annotation.SuppressLint
import android.bluetooth.*
import android.bluetooth.le.ScanCallback
import android.bluetooth.le.ScanResult
import android.content.Context
import android.os.Build
import android.os.Handler
import android.os.Looper
import android.os.SystemClock
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateListOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue

data class ScanItem(val name: String, val address: String, val rssi: Int)

@SuppressLint("MissingPermission")
object BleManager {
    private lateinit var ctx: Context
    private val main = Handler(Looper.getMainLooper())

    private var gatt: BluetoothGatt? = null
    @Volatile private var rx: BluetoothGattCharacteristic? = null
    private var tx: BluetoothGattCharacteristic? = null
    private var wantConnect = false

    private val queue = ArrayDeque<ByteArray>()
    private var writing = false
    private val rxBuf = StringBuilder()

    val results = mutableStateListOf<ScanItem>()
    var scanning by mutableStateOf(false)

    /** Hash ikon Maps yang terakhir terkirim (di-reset saat putus / navigasi selesai). */
    @Volatile var iconHash = 0

    private var waitingTest = false
    private var testAt = 0L

    fun init(c: Context) { if (!::ctx.isInitialized) ctx = c.applicationContext }

    private val adapter: BluetoothAdapter?
        get() = ctx.getSystemService(BluetoothManager::class.java)?.adapter

    // ---------------- SCAN ----------------
    private val scanCb = object : ScanCallback() {
        override fun onScanResult(callbackType: Int, r: ScanResult) {
            val name = r.scanRecord?.deviceName ?: r.device.name ?: return
            val item = ScanItem(name, r.device.address, r.rssi)
            main.post {
                val i = results.indexOfFirst { it.address == item.address }
                if (i >= 0) results[i] = item else results.add(item)
            }
        }
        override fun onScanFailed(errorCode: Int) { main.post { scanning = false } }
    }

    fun startScan() {
        val sc = adapter?.bluetoothLeScanner ?: run { AppState.status = "Bluetooth mati"; return }
        results.clear()
        scanning = true
        sc.startScan(scanCb)
        main.postDelayed({ stopScan() }, 10_000)
    }

    fun stopScan() {
        if (!scanning) return
        scanning = false
        try { adapter?.bluetoothLeScanner?.stopScan(scanCb) } catch (_: Exception) {}
    }

    // ---------------- CONNECT ----------------
    fun connect(address: String) {
        stopScan()
        if (address.isBlank()) return
        wantConnect = true
        AppState.connected = false
        rx = null; tx = null; iconHash = 0
        synchronized(queue) { queue.clear(); writing = false }
        rxBuf.clear()
        gatt?.disconnect()
        gatt?.close()
        gatt = null
        val dev = try { adapter?.getRemoteDevice(address) } catch (_: IllegalArgumentException) { null }
            ?: run { AppState.status = "Alamat perangkat BLE tidak valid / Bluetooth mati"; return }
        AppState.status = "Menghubungkan…"
        gatt = dev.connectGatt(ctx, false, cb, BluetoothDevice.TRANSPORT_LE)
    }

    fun disconnect(forget: Boolean) {
        wantConnect = false
        gatt?.disconnect()
        if (forget) { AppState.deviceAddress = ""; AppState.deviceName = ""; AppState.save() }
        AppState.status = "Belum terhubung"
    }

    private val cb = object : BluetoothGattCallback() {
        override fun onConnectionStateChange(g: BluetoothGatt, status: Int, newState: Int) {
            if (g !== gatt) { g.close(); return }
            if (status == BluetoothGatt.GATT_SUCCESS && newState == BluetoothProfile.STATE_CONNECTED) {
                main.post {
                    AppState.connected = false
                    AppState.status = "Terhubung, menyiapkan layanan…"
                }
                // Jangan bergantung pada callback MTU: beberapa perangkat menolak requestMtu.
                if (!g.requestMtu(185)) g.discoverServices()
            } else if (newState == BluetoothProfile.STATE_DISCONNECTED || status != BluetoothGatt.GATT_SUCCESS) {
                g.close()
                if (g === gatt) gatt = null
                rx = null; tx = null; iconHash = 0
                synchronized(queue) { queue.clear(); writing = false }
                main.post {
                    AppState.connected = false
                    AppState.status = if (wantConnect) "Koneksi gagal/terputus, mencoba lagi…" else "Belum terhubung"
                }
                if (wantConnect) {
                    val addr = AppState.deviceAddress
                    main.postDelayed({ if (wantConnect && gatt == null && addr.isNotBlank()) connect(addr) }, 3000)
                }
            }
        }

        override fun onMtuChanged(g: BluetoothGatt, mtu: Int, status: Int) {
            if (g === gatt) g.discoverServices()
        }

        override fun onServicesDiscovered(g: BluetoothGatt, status: Int) {
            if (g !== gatt) return
            if (status != BluetoothGatt.GATT_SUCCESS) {
                main.post { AppState.connected = false; AppState.status = "Gagal membaca layanan BLE ($status)" }
                return
            }
            val svc = g.getService(Protocol.SERVICE)
            rx = svc?.getCharacteristic(Protocol.RX)
            tx = svc?.getCharacteristic(Protocol.TX)
            if (rx == null || tx == null) {
                rx = null; tx = null
                main.post {
                    AppState.connected = false
                    AppState.status = "UUID layanan/karakteristik WA-NOTIF tidak lengkap"
                }
                return
            }
            val t = tx!!
            val d = t.getDescriptor(Protocol.CCCD)
            if (d == null) {
                main.post { AppState.connected = false; AppState.status = "Descriptor notifikasi BLE (CCCD) tidak ditemukan" }
                return
            }
            if (!g.setCharacteristicNotification(t, true)) {
                main.post { AppState.connected = false; AppState.status = "Gagal mengaktifkan notifikasi BLE" }
                return
            }
            if (Build.VERSION.SDK_INT >= 33) {
                val result = g.writeDescriptor(d, BluetoothGattDescriptor.ENABLE_NOTIFICATION_VALUE)
                if (result != BluetoothStatusCodes.SUCCESS) {
                    main.post { AppState.connected = false; AppState.status = "Gagal mendaftarkan notifikasi BLE ($result)" }
                }
            } else {
                d.value = BluetoothGattDescriptor.ENABLE_NOTIFICATION_VALUE
                if (!g.writeDescriptor(d)) {
                    main.post { AppState.connected = false; AppState.status = "Gagal mendaftarkan notifikasi BLE" }
                }
            }
        }

        override fun onDescriptorWrite(g: BluetoothGatt, d: BluetoothGattDescriptor, status: Int) {
            if (g !== gatt) return
            if (status == BluetoothGatt.GATT_SUCCESS) ready()
            else main.post { AppState.connected = false; AppState.status = "Notifikasi BLE gagal diaktifkan ($status)" }
        }

        override fun onCharacteristicWrite(g: BluetoothGatt, c: BluetoothGattCharacteristic, status: Int) {
            synchronized(queue) { writing = false }
            pump()
        }

        @Deprecated("tetap dipanggil di API 33+ lewat implementasi default")
        override fun onCharacteristicChanged(g: BluetoothGatt, c: BluetoothGattCharacteristic) {
            c.value?.let { appendNotification(it) }
        }

        // Android 13+ menyediakan payload langsung pada callback ini.
        override fun onCharacteristicChanged(g: BluetoothGatt, c: BluetoothGattCharacteristic, value: ByteArray) {
            appendNotification(value)
        }
    }

    private fun appendNotification(value: ByteArray) {
        if (value.isEmpty()) return
        val chunk = value.toString(Charsets.US_ASCII)
        main.post {
            rxBuf.append(chunk)
            main.removeCallbacks(flushRx)
            main.postDelayed(flushRx, 150)
        }
    }

    private val flushRx = Runnable {
        val line = rxBuf.toString().trim(); rxBuf.clear()
        if (line.isNotEmpty()) onLine(line)
    }

    private fun ready() {
        if (gatt == null || rx == null || tx == null) return
        main.post {
            AppState.connected = true
            AppState.status = "Terhubung ke ${AppState.deviceName.ifBlank { AppState.deviceAddress }}"
            send(Protocol.cfgGet())            // ambil mode & durasi dari ESP
        }
    }

    // ---------------- BALASAN ESP ----------------
    private val cfgRe = Regex("M=(\\d)\\s+WA=(\\d+)\\s+MP=(\\d+)")

    private fun onLine(line: String) {
        AppState.lastReply = line
        cfgRe.find(line)?.let {
            AppState.displayMode = it.groupValues[1].toInt().coerceIn(0, 2)
            AppState.waDur = it.groupValues[2].toInt().coerceIn(2, 60)
            AppState.navDur = it.groupValues[3].toInt().coerceIn(2, 60)
            AppState.save()
            if (waitingTest) {
                waitingTest = false
                AppState.testResult = "NORMAL ✓  ESP32 membalas (${SystemClock.elapsedRealtime() - testAt} ms)"
            }
        }
        if (line.startsWith("OK mode=")) {                      // tombol di ESP mengganti mode
            line.substringAfter("OK mode=").trim().toIntOrNull()?.let { AppState.displayMode = it.coerceIn(0, 2); AppState.save() }
        }
    }

    // ---------------- KIRIM ----------------
    /** Satu pesan = satu tulis (firmware tidak menyambung potongan). */
    fun send(line: String) {
        if (rx == null) return
        var bytes = line.toByteArray(Charsets.US_ASCII)
        if (bytes.size > 199) bytes = bytes.copyOf(199)
        synchronized(queue) {
            if (line.startsWith("GPS|") && queue.size > 3) return
            queue.add(bytes)
        }
        pump()
    }

    private fun pump() {
        synchronized(queue) {
            if (writing) return
            val msg = queue.removeFirstOrNull() ?: return
            val g = gatt; val c = rx
            if (g == null || c == null) { queue.clear(); return }
            writing = true
            val ok = if (Build.VERSION.SDK_INT >= 33)
                g.writeCharacteristic(c, msg, BluetoothGattCharacteristic.WRITE_TYPE_DEFAULT) == BluetoothStatusCodes.SUCCESS
            else {
                c.writeType = BluetoothGattCharacteristic.WRITE_TYPE_DEFAULT
                c.value = msg
                g.writeCharacteristic(c)
            }
            if (!ok) writing = false
        }
    }

    // ---------------- TES ----------------
    fun test() {
        if (!AppState.connected) { AppState.testResult = "TIDAK TERHUBUNG — pairing dulu (ikon Bluetooth kanan atas)"; return }
        AppState.testResult = "Mengetes…"
        waitingTest = true
        testAt = SystemClock.elapsedRealtime()
        send(Protocol.cfgGet())
        main.postDelayed({
            if (waitingTest) {
                waitingTest = false
                AppState.testResult = if (AppState.connected)
                    "Terkirim, tapi ESP32 tidak membalas (cek UUID / notify ...0003)"
                else "TERPUTUS saat tes"
            }
        }, 2500)
    }
}
