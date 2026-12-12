package br.com.humm.crvlogger.debug

import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.update
import java.text.SimpleDateFormat
import java.util.Date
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
            linhas.addLast("${fmt.format(Date())} [$tag] $msg")
        }
        _versao.update { it + 1 }
    }

    fun ultimas(n: Int): List<String> = synchronized(this) { linhas.toList().takeLast(n) }

    fun texto(): String = synchronized(this) { linhas.joinToString("\n") }

    fun limpar() {
        synchronized(this) { linhas.clear() }
        _versao.update { it + 1 }
    }
}
