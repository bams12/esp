package id.rsservice.wanotif

import android.app.Notification
import android.graphics.Bitmap
import android.graphics.Canvas
import android.graphics.Color
import android.os.Handler
import android.os.Looper
import android.os.SystemClock
import android.service.notification.NotificationListenerService
import android.service.notification.StatusBarNotification
import android.util.Log
import android.view.View
import android.view.ViewGroup
import android.widget.FrameLayout
import android.widget.TextView

class NotifListener : NotificationListenerService() {
    private val waPkgs = setOf("com.whatsapp", "com.whatsapp.w4b")
    private val mapsPkgs = setOf("com.google.android.apps.maps", "com.google.android.apps.mapslite")
    private val h = Handler(Looper.getMainLooper())
    private val TAG = "WN"
    private val DEBUG = true                       // true = catat semua notif Maps di Logcat (filter: WN)

    private var lastWa = ""; private var lastWaAt = 0L
    private var lastNav = ""; private var lastNavAt = 0L
    private var navActive = false

    // Firmware menganggap navigasi selesai kalau 120 dtk tanpa data -> kirim ulang tiap 30 dtk selama navigasi aktif
    private val keepAlive = object : Runnable {
        override fun run() {
            if (navActive && lastNav.isNotEmpty()) { BleManager.send(lastNav); h.postDelayed(this, 30_000) }
        }
    }

    // MAPS_END ditunda 3 dtk: Maps kadang menghapus lalu memposting ulang notifnya saat berpindah layar
    private val endNav = Runnable {
        navActive = false; lastNav = ""; BleManager.iconHash = 0
        h.removeCallbacks(keepAlive)
        BleManager.send(Protocol.mapsEnd())
    }

    override fun onListenerConnected() {
        Log.d(TAG, "listener tersambung")
        // Sinkronkan navigasi yang sudah berjalan saat listener aktif kembali.
        // Tanpa ini, Maps bisa tidak mem-posting ulang notifikasi setelah aplikasi dibuka.
        try {
            activeNotifications
                ?.filter { it.packageName in mapsPkgs }
                ?.forEach { onNotificationPosted(it) }
        } catch (e: Exception) {
            Log.e(TAG, "gagal sinkron notifikasi Maps aktif", e)
        }
    }

    override fun onNotificationPosted(sbn: StatusBarNotification) {
        val n = sbn.notification ?: return
        val ex = n.extras ?: return
        val title = ex.getCharSequence(Notification.EXTRA_TITLE)?.toString() ?: ""
        val text = (ex.getCharSequence(Notification.EXTRA_TEXT) ?: ex.getCharSequence(Notification.EXTRA_BIG_TEXT))?.toString() ?: ""
        val sub = ex.getCharSequence(Notification.EXTRA_SUB_TEXT)?.toString() ?: ""
        try {
            when {
                sbn.packageName in waPkgs -> handleWa(n, title, text)
                sbn.packageName in mapsPkgs -> handleMaps(sbn, n, title, text, sub)
            }
        } catch (e: Exception) {
            Log.e(TAG, "gagal proses notif ${sbn.packageName}", e)       // jangan sampai listener mati
        }
    }

    override fun onNotificationRemoved(sbn: StatusBarNotification) {
        val n = sbn.notification
        if (sbn.packageName in waPkgs && n?.category == Notification.CATEGORY_CALL) BleManager.send(Protocol.waClear())
        if (sbn.packageName in mapsPkgs && navActive) {
            h.removeCallbacks(endNav)
            h.postDelayed(endNav, 3000)
        }
    }

    /** Sama seperti versi lama: '|' dan baris baru dibuang, panjang dibatasi (buffer ESP 200 byte). */
    private fun clean(s: String?, max: Int): String =
        (s ?: "").replace('|', '/').replace('\n', ' ').trim().take(max)

    private fun handleWa(n: Notification, title: String, text: String) {
        if (n.category == Notification.CATEGORY_CALL) {                    // panggilan WhatsApp
            val key = "CALL|$title"
            val now = SystemClock.elapsedRealtime()
            if (key == lastWa && now - lastWaAt < 5000) return
            lastWa = key; lastWaAt = now
            BleManager.send(Protocol.waCall(title.ifBlank { "Panggilan" }))
            return
        }
        if (n.flags and Notification.FLAG_GROUP_SUMMARY != 0) return
        if (n.flags and Notification.FLAG_ONGOING_EVENT != 0) return
        if (title.isBlank() || text.isBlank()) return
        if (Regex("(\\d+) (pesan|new messages?)", RegexOption.IGNORE_CASE).containsMatchIn(text) && title.equals("WhatsApp", true)) return
        val key = "$title|$text"
        val now = SystemClock.elapsedRealtime()
        if (key == lastWa && now - lastWaAt < 3000) return
        lastWa = key; lastWaAt = now
        BleManager.send(Protocol.wa(title, text))
    }

    private fun handleMaps(sbn: StatusBarNotification, n: Notification, title: String, text: String, sub: String) {
        if (DEBUG) Log.d(TAG, "MAPS pkg=${sbn.packageName} flags=${n.flags} cat=${n.category} ch=${n.channelId} title='$title' text='$text' sub='$sub'")

        // 1) Tanpa filter ongoing/kategori (versi lama juga menerima semua notif Maps dan berhasil)

        // 2) Teks: dari extras, kalau kosong baca dari tampilan notif (RemoteViews)
        var t = title; var x = text; var s = sub
        if (t.isBlank() && x.isBlank()) {
            val v = viewTexts(n)
            if (DEBUG) Log.d(TAG, "MAPS teks dari view: $v")
            t = v.getOrElse(0) { "" }; x = v.getOrElse(1) { "" }; s = v.getOrElse(2) { "" }
        }
        if (t.isBlank() && x.isBlank()) { if (DEBUG) Log.d(TAG, "MAPS dilewati: teks kosong"); return }

        h.removeCallbacks(endNav)                                          // notif muncul lagi -> batalkan MAPS_END tertunda
        val line = Protocol.maps(clean(t, 50), clean(x, 70), clean(s, 40))
        val now = SystemClock.elapsedRealtime()
        if (line == lastNav || now - lastNavAt < 500) return
        lastNavAt = now

        // 3) Kirim TEKS DULU, ikon belok menyusul pelan-pelan (tulis BLE tidak boleh menumpuk)
        BleManager.send(line)
        lastNav = line
        if (!navActive) { navActive = true; h.removeCallbacks(keepAlive); h.postDelayed(keepAlive, 30_000) }

        iconBytes(n)?.let { b ->
            val hash = b.contentHashCode()
            if (hash != BleManager.iconHash) {
                BleManager.iconHash = hash
                for (i in 0 until 8) {
                    h.postDelayed({
                        val sb = StringBuilder(128)
                        for (k in 0 until 64) sb.append(String.format("%02X", b[i * 64 + k].toInt() and 0xFF))
                        BleManager.send(Protocol.mapsIcon(i, sb.toString()))
                    }, 120L + i * 70L)
                }
            }
        }
    }

    /** Ambil semua teks dari tampilan notif kustom (Maps sering memakai RemoteViews, extras-nya kosong). */
    private fun viewTexts(n: Notification): List<String> {
        val out = ArrayList<String>()
        val views = ArrayList<android.widget.RemoteViews>()
        try { n.bigContentView?.let { views.add(it) } } catch (_: Exception) {}
        try { n.contentView?.let { views.add(it) } } catch (_: Exception) {}
        try { Notification.Builder.recoverBuilder(this, n).createBigContentView()?.let { views.add(it) } } catch (_: Exception) {}
        for (rv in views) {
            try { collect(rv.apply(applicationContext, FrameLayout(applicationContext)), out) } catch (_: Exception) {}
            if (out.isNotEmpty()) break
        }
        return out.distinct()
    }

    private fun collect(v: View, out: MutableList<String>) {
        if (v is TextView) v.text?.toString()?.trim()?.takeIf { it.isNotEmpty() }?.let { out.add(it) }
        if (v is ViewGroup) for (i in 0 until v.childCount) collect(v.getChildAt(i), out)
    }

    /** Large icon notif Maps -> bitmap 64x64 1-bit (512 byte, baris demi baris, bit kiri = MSB). */
    private fun iconBytes(n: Notification): ByteArray? {
        val icon = try { n.getLargeIcon() } catch (_: Exception) { null } ?: return null
        val d = try { icon.loadDrawable(this) } catch (_: Exception) { null } ?: return null
        val bmp = Bitmap.createBitmap(64, 64, Bitmap.Config.ARGB_8888)
        d.setBounds(0, 0, 64, 64); d.draw(Canvas(bmp))
        val px = IntArray(64 * 64); bmp.getPixels(px, 0, 64, 0, 0, 64, 64)
        val lit = BooleanArray(64 * 64)
        var count = 0
        for (i in px.indices) {
            val c = px[i]
            val lum = (0.299f * Color.red(c) + 0.587f * Color.green(c) + 0.114f * Color.blue(c))
            if (Color.alpha(c) > 96 && lum > 140f) { lit[i] = true; count++ }
        }
        val invert = count > px.size / 2            // yang menyala harus panahnya (bagian kecil)
        val out = ByteArray(512)
        for (y in 0 until 64) for (x in 0 until 64) {
            if (lit[y * 64 + x] != invert) out[y * 8 + (x shr 3)] = (out[y * 8 + (x shr 3)].toInt() or (0x80 shr (x and 7))).toByte()
        }
        return out
    }
}