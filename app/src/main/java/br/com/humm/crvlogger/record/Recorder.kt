package br.com.humm.crvlogger.record

import br.com.humm.crvlogger.pid.PidDef
import java.io.BufferedWriter
import java.io.File
import java.io.FileOutputStream
import java.io.IOException
import java.io.OutputStreamWriter
import java.util.Locale

class ResumoPid(val pid: PidDef) {
    var n = 0
    var soma = 0.0
    var min = Double.MAX_VALUE
    var max = -Double.MAX_VALUE
    var suspeitas = 0
}

/**
 * Grava a sessão em disco de forma incremental: `<base>.csv` (formato do Car Scanner mais a coluna FLAG)
 * e `<base>_eventos.csv`. Sem dependência de Android; o relógio vem de fora.
 */
class Recorder(val dir: File, val base: String, private val relogio: () -> Long) {
    private val t0 = relogio()
    private val arqCsv = File(dir, "$base.csv")
    private val arqEv = File(dir, "${base}_eventos.csv")
    private val csv: BufferedWriter
    private val ev: BufferedWriter
    private val resumos = LinkedHashMap<Int, ResumoPid>()

    /** Posição [lat, lon] atual, ou null sem GPS. Vai nas colunas LATITUDE/LONGTITUDE. */
    @Volatile
    var fontePosicao: (() -> DoubleArray?)? = null

    @Volatile
    var linhas = 0
        private set

    init {
        dir.mkdirs()
        csv = BufferedWriter(OutputStreamWriter(FileOutputStream(arqCsv), Charsets.UTF_8), 16 * 1024)
        ev = BufferedWriter(OutputStreamWriter(FileOutputStream(arqEv), Charsets.UTF_8))
        csv.write("SECONDS;PID;VALUE;UNITS;LATITUDE;LONGTITUDE;FLAG\n")
        ev.write("SECONDS;TIPO;ORIGEM;TEXTO\n")
    }

    private fun seg(): Double = (relogio() - t0) / 1000.0

    /** Grava uma leitura. Devolve true se ela caiu fora da faixa plausível (flag "suspeita"). */
    @Synchronized
    fun leitura(p: PidDef, valor: Double): Boolean {
        val f = p.faixa
        val suspeita = valor.isNaN() || valor.isInfinite() || (f != null && valor !in f)
        try {
            escreverLinha(p.nome, valor, p.unidade, if (suspeita) "suspeita" else "")
        } catch (_: IOException) {
            return suspeita
        }
        linhas++
        val r = resumos.getOrPut(p.id) { ResumoPid(p) }
        r.n++
        if (suspeita) r.suspeitas++
        if (!valor.isNaN() && !valor.isInfinite()) {
            r.soma += valor
            if (valor < r.min) r.min = valor
            if (valor > r.max) r.max = valor
        }
        return suspeita
    }

    private fun escreverLinha(nome: String, valor: Double, unidade: String, flag: String) {
        val pos = fontePosicao?.invoke()
        val lat = if (pos != null) String.format(Locale.US, "%.6f", pos[0]) else "0"
        val lon = if (pos != null) String.format(Locale.US, "%.6f", pos[1]) else "0"
        csv.write(String.format(Locale.US, "%.3f;%s;%.3f;%s;%s;%s;%s\n", seg(), nome, valor, unidade, lat, lon, flag))
    }

    /** Linha que não vem de um PID (GPS): entra no CSV, fora do resumo por PID. */
    @Synchronized
    fun extra(nome: String, unidade: String, valor: Double) {
        try {
            escreverLinha(nome, valor, unidade, "")
            linhas++
        } catch (_: IOException) {
        }
    }

    @Synchronized
    fun evento(tipo: String, origem: String, texto: String = "") {
        try {
            ev.write(String.format(Locale.US, "%.3f;%s;%s;%s\n", seg(), tipo, origem, texto))
            ev.flush()
        } catch (_: IOException) {
        }
    }

    @Synchronized
    fun flush() {
        try {
            csv.flush()
            ev.flush()
        } catch (_: IOException) {
        }
    }

    @Synchronized
    fun fechar() {
        try {
            csv.close()
        } catch (_: IOException) {
        }
        try {
            ev.close()
        } catch (_: IOException) {
        }
    }

    fun tamanho(): Long = arqCsv.length()

    @Synchronized
    fun resumo(): List<ResumoPid> = resumos.values.toList()
}
