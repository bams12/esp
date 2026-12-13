package id.rsservice.wanotif

import android.annotation.SuppressLint
import android.app.*
import android.content.*
import android.content.pm.PackageManager
import android.content.pm.ServiceInfo
import android.location.*
import android.net.Uri
import android.os.*
import android.provider.ContactsContract
import android.telephony.TelephonyManager
import androidx.core.app.NotificationCompat
import androidx.core.app.ServiceCompat
import androidx.core.content.ContextCompat

class BridgeService : Service() {
    private var calls: CallMonitor? = null
    private var gps: GpsFeeder? = null

    override fun onBind(i: Intent?): IBinder? = null

    override fun onCreate() {
        super.onCreate()
        AppState.init(applicationContext)
        BleManager.init(applicationContext)
    }

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        val nm = getSystemService(NotificationManager::class.java)
        nm.createNotificationChannel(NotificationChannel("bridge", "Koneksi ESP32", NotificationManager.IMPORTANCE_LOW))
        val notif = NotificationCompat.Builder(this, "bridge")
            .setSmallIcon(android.R.drawable.stat_sys_data_bluetooth)
            .setContentTitle("WA-NOTIF aktif")
            .setContentText("Mengirim notif, panggilan, Maps & GPS ke ESP32")
            .setOngoing(true)
            .setContentIntent(PendingIntent.getActivity(this, 0, Intent(this, MainActivity::class.java), PendingIntent.FLAG_IMMUTABLE))
            .build()
        val type = if (Build.VERSION.SDK_INT >= 30)
            ServiceInfo.FOREGROUND_SERVICE_TYPE_LOCATION or ServiceInfo.FOREGROUND_SERVICE_TYPE_CONNECTED_DEVICE
        else 0
        try {
            ServiceCompat.startForeground(this, 1, notif, if (Build.VERSION.SDK_INT >= 29 && type == 0) ServiceInfo.FOREGROUND_SERVICE_TYPE_LOCATION else type)
        } catch (e: Exception) { stopSelf(); return START_NOT_STICKY }

        if (calls == null) {
            calls = CallMonitor(this)
            ContextCompat.registerReceiver(this, calls, IntentFilter(TelephonyManager.ACTION_PHONE_STATE_CHANGED), ContextCompat.RECEIVER_EXPORTED)
        }
        if (gps == null) { gps = GpsFeeder(this); gps?.start() }
        if (!AppState.connected && AppState.deviceAddress.isNotBlank()) BleManager.connect(AppState.deviceAddress)
        return START_STICKY
    }

    override fun onDestroy() {
        calls?.let { try { unregisterReceiver(it) } catch (_: Exception) {} }
        gps?.stop()
        calls = null; gps = null
        super.onDestroy()
    }
}

/** Pantau status panggilan: masuk, diangkat, tak terjawab, keluar, selesai. */
class CallMonitor(private val ctx: Context) : BroadcastReceiver() {
    private var last = 0           // 0 idle, 1 ringing, 2 offhook
    private var number: String? = null

    override fun onReceive(c: Context, i: Intent) {
        if (i.action != TelephonyManager.ACTION_PHONE_STATE_CHANGED) return
        val st = when (i.getStringExtra(TelephonyManager.EXTRA_STATE)) {
            TelephonyManager.EXTRA_STATE_RINGING -> 1
            TelephonyManager.EXTRA_STATE_OFFHOOK -> 2
            else -> 0
        }
        val num = i.getStringExtra(TelephonyManager.EXTRA_INCOMING_NUMBER)
        when (st) {
            1 -> {
                val firstNumber = number == null && num != null
                if (num != null) number = num
                if (last != 1 || firstNumber) BleManager.send(Protocol.callIn(nameOf(number)))
            }
            2 -> {
                if (last == 1) BleManager.send(Protocol.callAnswered())
                else if (last == 0) BleManager.send(Protocol.callOut())
            }
            0 -> {
                if (last == 1) BleManager.send(Protocol.callMissed(nameOf(number)))
                else if (last == 2) BleManager.send(Protocol.callEnd())
                number = null
            }
        }
        last = st
    }

    private fun nameOf(num: String?): String {
        if (num.isNullOrBlank()) return "Tidak dikenal"
        if (ContextCompat.checkSelfPermission(ctx, android.Manifest.permission.READ_CONTACTS) == PackageManager.PERMISSION_GRANTED) {
            try {
                val uri = Uri.withAppendedPath(ContactsContract.PhoneLookup.CONTENT_FILTER_URI, Uri.encode(num))
                ctx.contentResolver.query(uri, arrayOf(ContactsContract.PhoneLookup.DISPLAY_NAME), null, null, null)?.use {
                    if (it.moveToFirst()) return it.getString(0)
                }
            } catch (_: Exception) {}
        }
        return num
    }
}

/** Baca GPS HP: jumlah satelit, kekuatan sinyal (rata-rata C/N0 satelit terpakai), kecepatan, akurasi. */
@SuppressLint("MissingPermission")
class GpsFeeder(private val ctx: Context) {
    private val lm = ctx.getSystemService(LocationManager::class.java)
    private val h = Handler(Looper.getMainLooper())
    private var lastFix = 0L
    private var kmh = 0f
    private var acc = 0f
    private var used = 0
    private var vis = 0
    private var snr = 0f
    private var prev: Location? = null
    private var lastSave = 0L

    private val loc = object : LocationListener {
        override fun onLocationChanged(l: Location) {
            lastFix = SystemClock.elapsedRealtime()
            kmh = if (l.hasSpeed()) l.speed * 3.6f else 0f
            acc = l.accuracy
            val p = prev
            if (p != null && l.accuracy < 25f && l.hasSpeed() && l.speed > 1f) AppState.tripM += p.distanceTo(l)
            prev = l
        }
        @Deprecated("API lama") override fun onStatusChanged(p: String?, s: Int, e: Bundle?) {}
        override fun onProviderEnabled(p: String) {}
        override fun onProviderDisabled(p: String) {}
    }

    private val gnss = object : GnssStatus.Callback() {
        override fun onSatelliteStatusChanged(s: GnssStatus) {
            var u = 0; var sum = 0f
            for (i in 0 until s.satelliteCount) if (s.usedInFix(i)) { u++; sum += s.getCn0DbHz(i) }
            used = u; vis = s.satelliteCount; snr = if (u > 0) sum / u else 0f
        }
    }

    private val tick = object : Runnable {
        override fun run() {
            val fix = SystemClock.elapsedRealtime() - lastFix < 3000
            val on = lm.isProviderEnabled(LocationManager.GPS_PROVIDER)
            AppState.gpsEnabled = on
            AppState.gpsFix = fix; AppState.gpsUsed = used; AppState.gpsVisible = vis
            AppState.gpsSnr = snr; AppState.gpsSpeed = if (fix) kmh else 0f; AppState.gpsAcc = acc
            if (fix) BleManager.send(Protocol.gps(Math.round(kmh), AppState.tripM.toLong(), Math.round(acc), used, Math.round(snr)))
            if (SystemClock.elapsedRealtime() - lastSave > 30_000) { lastSave = SystemClock.elapsedRealtime(); AppState.save() }
            h.postDelayed(this, 1000)
        }
    }

    fun start() {
        try {
            lm.requestLocationUpdates(LocationManager.GPS_PROVIDER, 1000L, 0f, loc, Looper.getMainLooper())
            lm.registerGnssStatusCallback(gnss, h)
        } catch (_: SecurityException) {}
        h.post(tick)
    }

    fun stop() {
        h.removeCallbacks(tick)
        try { lm.removeUpdates(loc); lm.unregisterGnssStatusCallback(gnss) } catch (_: Exception) {}
    }
}
