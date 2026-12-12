package br.com.humm.crvlogger.bluetooth

import android.annotation.SuppressLint
import android.bluetooth.BluetoothAdapter
import android.bluetooth.BluetoothDevice
import android.bluetooth.BluetoothSocket
import android.os.SystemClock
import br.com.humm.crvlogger.debug.DebugLog
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.delay
import kotlinx.coroutines.withContext
import java.io.IOException
import java.io.InputStream
import java.io.OutputStream
import java.util.UUID

/** Socket Bluetooth clássico (SPP) com troca de comando e resposta até o prompt `>` do ELM327. */
@SuppressLint("MissingPermission")
class BluetoothTransport {

    @Volatile
    private var socket: BluetoothSocket? = null
    private var entrada: InputStream? = null
    private var saida: OutputStream? = null

    suspend fun conectar(dispositivo: BluetoothDevice) = withContext(Dispatchers.IO) {
        fechar()
        BluetoothAdapter.getDefaultAdapter()?.cancelDiscovery()
        DebugLog.log("BT", "Conectando (pareamento=${dispositivo.bondState})")
        val fabricas = listOf<Pair<String, () -> BluetoothSocket>>(
            "SPP padrão" to { dispositivo.createRfcommSocketToServiceRecord(SPP_UUID) },
            "SPP inseguro" to { dispositivo.createInsecureRfcommSocketToServiceRecord(SPP_UUID) },
            "canal 1" to {
                dispositivo.javaClass.getMethod("createRfcommSocket", Int::class.javaPrimitiveType)
                    .invoke(dispositivo, 1) as BluetoothSocket
            },
        )
        var ultimo: IOException? = null
        var s: BluetoothSocket? = null
        for ((nome, criar) in fabricas) {
            val tentativa = criar()
            // O socket vai para o campo antes de connect(), para fechar() conseguir abortar uma conexão pendente.
            socket = tentativa
            try {
                tentativa.connect()
                s = tentativa
                DebugLog.log("BT", "Aberto por: $nome")
                break
            } catch (e: IOException) {
                if (socket !== tentativa) throw e // fechar() foi chamado: conexão cancelada
                DebugLog.log("BT", "Falha em $nome: ${e.javaClass.simpleName} ${e.message}")
                try {
                    tentativa.close()
                } catch (_: IOException) {
                }
                ultimo = e
            }
        }
        val aberto = s ?: throw (ultimo ?: IOException("sem conexão"))
        entrada = aberto.inputStream
        saida = aberto.outputStream
        DebugLog.log("BT", "Conectado")
    }

    /**
     * Envia [cmd] e espera a resposta até o prompt `>`. Devolve null se estourar [timeoutMs].
     * Lança IOException se o Bluetooth cair.
     */
    suspend fun trocar(cmd: String, timeoutMs: Long): String? = withContext(Dispatchers.IO) {
        val o = saida ?: throw IOException("sem conexão")
        val i = entrada ?: throw IOException("sem conexão")
        while (i.available() > 0) i.read()
        o.write((cmd + "\r").toByteArray(Charsets.US_ASCII))
        o.flush()
        val sb = StringBuilder()
        val limite = SystemClock.elapsedRealtime() + timeoutMs
        val buf = ByteArray(256)
        var resultado: String? = null
        while (true) {
            val n = i.available()
            if (n > 0) {
                val r = i.read(buf, 0, minOf(n, buf.size))
                if (r < 0) throw IOException("fim do fluxo")
                for (k in 0 until r) sb.append((buf[k].toInt() and 0xFF).toChar())
                if (sb.indexOf(">") >= 0) {
                    resultado = sb.toString()
                    break
                }
            } else {
                if (SystemClock.elapsedRealtime() > limite) break
                delay(3)
            }
        }
        resultado
    }

    /**
     * Depois de um timeout, a resposta atrasada do adaptador contaminaria o próximo comando.
     * Espera o prompt pendente (ou força um com `\r`) e descarta o que sobrar.
     */
    suspend fun ressincronizar() = withContext(Dispatchers.IO) {
        val i = entrada ?: return@withContext
        val o = saida ?: return@withContext
        try {
            var viuPrompt = esperarPrompt(i, 1500)
            if (!viuPrompt) {
                o.write("\r".toByteArray(Charsets.US_ASCII))
                o.flush()
                viuPrompt = esperarPrompt(i, 1500)
            }
            while (i.available() > 0) i.read()
            DebugLog.log("BT", "Ressincronizado (prompt=${viuPrompt})")
        } catch (_: IOException) {
        }
    }

    private suspend fun esperarPrompt(i: InputStream, ms: Long): Boolean {
        val limite = SystemClock.elapsedRealtime() + ms
        val buf = ByteArray(64)
        while (SystemClock.elapsedRealtime() < limite) {
            val n = i.available()
            if (n > 0) {
                val r = i.read(buf, 0, minOf(n, buf.size))
                if (r < 0) return false
                for (k in 0 until r) if (buf[k] == '>'.code.toByte()) return true
            } else {
                delay(10)
            }
        }
        return false
    }

    fun fechar() {
        try {
            entrada?.close()
        } catch (_: IOException) {
        }
        try {
            saida?.close()
        } catch (_: IOException) {
        }
        try {
            socket?.close()
        } catch (_: IOException) {
        }
        entrada = null
        saida = null
        socket = null
    }

    companion object {
        val SPP_UUID: UUID = UUID.fromString("00001101-0000-1000-8000-00805F9B34FB")
    }
}
