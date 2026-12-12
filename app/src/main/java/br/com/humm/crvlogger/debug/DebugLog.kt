package br.com.humm.crvlogger.debug

import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.update
import java.text.SimpleDateFormat
import java.util.Date
import java.io.BufferedWriter
import java.io.File
import java.io.FileWriter
import java.io.IOException
import java.util.Locale

/** Log de depuração em memória (até 20 000 linhas). A interface observa [versao] para se atualizar. */
object DebugLog {
    private const val MAX = 20000
    private val linhas = ArrayDeque<String>()
    private val fmt = SimpleDateFormat("HH:mm:ss.SSS", Locale.US)
    private val _versao = MutableStateFlow(0L)
    val versao: StateFlow<Long> = _versao

    fun log(tag: String, msg: String) {
        synchronized(this) {
            if (linhas.size >= MAX) linhas.removeFirst()
            val l = "${fmt.format(Date())} [$tag] $msg"
            linhas.addLast(l)
            escreverArquivo(l)
        }
        _versao.update { it + 1 }
    }

    private var arquivo: BufferedWriter? = null
    private var arquivoAtual: File? = null
    private var arquivoAnterior: File? = null
    private var bytes = 0L

    /** Grava o log também em disco, para sobreviver a travamentos e reinícios. Guarda a sessão anterior. */
    fun iniciarArquivo(dir: File) {
        synchronized(this) {
            if (arquivo != null) return
            try {
                val atual = File(dir, "debug-atual.log")
                val anterior = File(dir, "debug-anterior.log")
                if (atual.exists()) {
                    anterior.delete()
                    atual.renameTo(anterior)
                }
                arquivoAtual = atual
                arquivoAnterior = anterior
                arquivo = BufferedWriter(FileWriter(atual, false))
                bytes = 0
            } catch (_: IOException) {
                arquivo = null
            }
        }
    }

    private fun escreverArquivo(l: String) {
        val w = arquivo ?: return
        try {
            w.write(l)
            w.write("\n")
            w.flush()
            bytes += l.length + 1
            if (bytes > 2_000_000) {
                w.close()
                arquivo = null
                val a = arquivoAtual
                val p = arquivoAnterior
                if (a != null && p != null) {
                    p.delete()
                    a.renameTo(p)
                    arquivo = BufferedWriter(FileWriter(a, false))
                    bytes = 0
                }
            }
        } catch (_: IOException) {
            arquivo = null
        }
    }

    /** Final do log da sessão anterior do app (a que terminou por reinício, travamento ou fechamento). */
    fun anterior(maxChars: Int = 300_000): String {
        val f = synchronized(this) { arquivoAnterior } ?: return ""
        return try {
            if (!f.exists()) "" else f.readText().takeLast(maxChars)
        } catch (_: IOException) {
            ""
        }
    }

    fun ultimas(n: Int): List<String> = synchronized(this) { linhas.toList().takeLast(n) }

    fun texto(): String = synchronized(this) { linhas.joinToString("\n") }

    fun limpar() {
        synchronized(this) { linhas.clear() }
        _versao.update { it + 1 }
    }
}
