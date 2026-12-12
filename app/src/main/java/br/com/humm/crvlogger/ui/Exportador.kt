package br.com.humm.crvlogger.ui

import android.app.ActivityManager
import android.content.Context
import android.content.Intent
import android.content.IntentFilter
import android.media.MediaScannerConnection
import android.os.BatteryManager
import android.os.Build
import android.os.Environment
import br.com.humm.crvlogger.Session
import br.com.humm.crvlogger.debug.DebugLog
import br.com.humm.crvlogger.debug.Stats
import br.com.humm.crvlogger.pid.hex2
import java.io.File
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale

/** Grava o log de depuração em Download/CRV-Logger/ (exige a permissão de armazenamento no Android 6). */
object Exportador {

    /** Copia a pasta de uma gravação para Download/CRV-Logger/<pasta>/. */
    fun copiarGravacao(ctx: Context, origem: File): File? {
        return try {
            val raiz = File(Environment.getExternalStoragePublicDirectory(Environment.DIRECTORY_DOWNLOADS), "CRV-Logger")
            val destino = File(raiz, origem.name)
            if (!destino.exists() && !destino.mkdirs()) return null
            val copias = ArrayList<String>()
            origem.listFiles()?.forEach {
                val d = File(destino, it.name)
                it.copyTo(d, overwrite = true)
                copias.add(d.path)
            }
            MediaScannerConnection.scanFile(ctx, copias.toTypedArray(), null, null)
            destino
        } catch (e: Exception) {
            DebugLog.log("ERRO", "Copiar gravação: ${e.message}")
            null
        }
    }

    fun exportar(ctx: Context): File? {
        return try {
            val dir = File(Environment.getExternalStoragePublicDirectory(Environment.DIRECTORY_DOWNLOADS), "CRV-Logger")
            if (!dir.exists() && !dir.mkdirs()) return null
            val nome = SimpleDateFormat("yyyy-MM-dd_HH-mm-ss", Locale.US).format(Date()) + "_debug.log"
            val arq = File(dir, nome)
            arq.writeText(montar(ctx))
            MediaScannerConnection.scanFile(ctx, arrayOf(arq.path), null, null)
            arq
        } catch (e: Exception) {
            DebugLog.log("ERRO", "Exportar: ${e.message}")
            null
        }
    }

    fun montar(ctx: Context, incluirAnterior: Boolean = true): String {
        val sb = StringBuilder()
        val versao = try {
            ctx.packageManager.getPackageInfo(ctx.packageName, 0).versionName
        } catch (e: Exception) {
            "?"
        }
        val bat = ctx.registerReceiver(null, IntentFilter(Intent.ACTION_BATTERY_CHANGED))
        val nivel = bat?.getIntExtra(BatteryManager.EXTRA_LEVEL, -1) ?: -1
        val escala = bat?.getIntExtra(BatteryManager.EXTRA_SCALE, -1) ?: -1
        val bateria = if (nivel >= 0 && escala > 0) "${nivel * 100 / escala}%" else "?"
        val mi = ActivityManager.MemoryInfo()
        (ctx.getSystemService(Context.ACTIVITY_SERVICE) as ActivityManager).getMemoryInfo(mi)
        val info = Session.info.value

        sb.appendLine("CRV Logger $versao - log de depuração")
        sb.appendLine("Gerado em: " + SimpleDateFormat("yyyy-MM-dd HH:mm:ss", Locale.US).format(Date()))
        sb.appendLine("Telefone: ${Build.MANUFACTURER} ${Build.MODEL}, Android ${Build.VERSION.RELEASE} (API ${Build.VERSION.SDK_INT})")
        sb.appendLine("Bateria: $bateria, memória livre: ${mi.availMem / (1024 * 1024)} MB")
        sb.appendLine("Adaptador: ${info.nome} ${info.endereco}")
        sb.appendLine("Versão (ATI): ${info.versao}")
        sb.appendLine("Tensão (ATRV): ${info.tensao}")
        sb.appendLine("Protocolo (ATDPN): ${info.protocolo}")
        sb.appendLine("PIDs declarados pela ECU: " + Session.ultimosSuportados.sorted().joinToString(" ") { hex2(it) })
        sb.appendLine()
        val teste = Session.textoTeste.value
        if (teste.isNotEmpty()) {
            sb.appendLine("--- ÚLTIMO TESTE DE VELOCIDADE ---")
            sb.appendLine(teste)
            sb.appendLine()
        }
        sb.appendLine("--- CONTADORES ---")
        sb.appendLine(Stats.resumo())
        sb.appendLine()
        sb.appendLine("--- LOG ---")
        sb.appendLine(DebugLog.texto())
        val ant = if (incluirAnterior) DebugLog.anterior() else ""
        if (ant.isNotEmpty()) {
            sb.appendLine()
            sb.appendLine("--- LOG DA SESSÃO ANTERIOR DO APP (final) ---")
            sb.appendLine(ant)
        }
        return sb.toString()
    }
}
