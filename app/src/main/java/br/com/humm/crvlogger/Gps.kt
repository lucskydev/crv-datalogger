package br.com.humm.crvlogger

import android.Manifest
import android.content.Context
import android.content.pm.PackageManager
import android.location.Location
import android.location.LocationListener
import android.location.LocationManager
import android.os.Bundle
import android.os.Looper
import android.os.SystemClock

/** GPS do telefone, ligado só durante a gravação. Guarda a última posição para o Recorder. */
object Gps : LocationListener {
    @Volatile private var ultima: Location? = null
    @Volatile private var quando = 0L
    private var gerente: LocationManager? = null

    fun iniciar(ctx: Context): Boolean {
        if (ctx.checkSelfPermission(Manifest.permission.ACCESS_FINE_LOCATION) != PackageManager.PERMISSION_GRANTED) return false
        ultima = null
        return try {
            val lm = ctx.getSystemService(Context.LOCATION_SERVICE) as LocationManager
            lm.requestLocationUpdates(LocationManager.GPS_PROVIDER, 1000L, 0f, this, Looper.getMainLooper())
            gerente = lm
            true
        } catch (e: Exception) {
            false
        }
    }

    fun parar() {
        try {
            gerente?.removeUpdates(this)
        } catch (_: Exception) {
        }
        gerente = null
        ultima = null
    }

    /** Última posição, só se tiver menos de 5 s. */
    fun atual(): Location? = ultima?.takeIf { SystemClock.elapsedRealtime() - quando < 5000 }

    fun posicao(): DoubleArray? = atual()?.let { doubleArrayOf(it.latitude, it.longitude) }

    override fun onLocationChanged(l: Location) {
        ultima = l
        quando = SystemClock.elapsedRealtime()
    }

    override fun onStatusChanged(provider: String?, status: Int, extras: Bundle?) {}
    override fun onProviderEnabled(provider: String) {}
    override fun onProviderDisabled(provider: String) {}
}
