package br.com.humm.crvlogger

import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.app.Service
import android.content.Context
import android.content.Intent
import android.os.Build
import android.os.IBinder
import android.os.PowerManager
import br.com.humm.crvlogger.ui.MainActivity

/**
 * Serviço em primeiro plano: mantém o processo vivo e o processador acordado com a tela apagada.
 * A gravação em si continua na [Session]; este serviço só segura o Android de congelar o app.
 */
class GravacaoService : Service() {
    private var trava: PowerManager.WakeLock? = null

    override fun onBind(intent: Intent?): IBinder? = null

    @Suppress("DEPRECATION")
    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        val abrir = PendingIntent.getActivity(this, 0, Intent(this, MainActivity::class.java), 0)
        val b = if (Build.VERSION.SDK_INT >= 26) {
            val nm = getSystemService(Context.NOTIFICATION_SERVICE) as NotificationManager
            nm.createNotificationChannel(NotificationChannel("rec", "Gravação", NotificationManager.IMPORTANCE_LOW))
            Notification.Builder(this, "rec")
        } else {
            Notification.Builder(this)
        }
        val n = b.setContentTitle("CRV Logger gravando")
            .setContentText("Toque para abrir")
            .setSmallIcon(android.R.drawable.ic_menu_mylocation)
            .setContentIntent(abrir)
            .setOngoing(true)
            .build()
        startForeground(1, n)
        if (trava == null) {
            val pm = getSystemService(Context.POWER_SERVICE) as PowerManager
            trava = pm.newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "crvlogger:gravacao").also { it.acquire() }
        }
        return START_NOT_STICKY
    }

    override fun onDestroy() {
        trava?.let { if (it.isHeld) it.release() }
        trava = null
        super.onDestroy()
    }

    companion object {
        fun iniciar(ctx: Context) {
            ctx.startService(Intent(ctx, GravacaoService::class.java))
        }

        fun parar(ctx: Context) {
            ctx.stopService(Intent(ctx, GravacaoService::class.java))
        }
    }
}
