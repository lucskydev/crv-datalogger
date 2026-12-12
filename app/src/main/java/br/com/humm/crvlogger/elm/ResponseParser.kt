package br.com.humm.crvlogger.elm

/** Interpretação das respostas do modo 01 (ATH0, ATS0 ligados). Sem dependência de Android. */
object ResponseParser {

    private val prefixoQuadro = Regex("^[0-9A-Fa-f]:")

    private fun ehHex(c: Char) = c in '0'..'9' || c in 'A'..'F' || c in 'a'..'f'

    fun hexBytes(linha: String): ByteArray? {
        val s = linha.replace(" ", "")
        if (s.isEmpty() || s.length % 2 != 0) return null
        if (!s.all { ehHex(it) }) return null
        return ByteArray(s.length / 2) { s.substring(it * 2, it * 2 + 2).toInt(16).toByte() }
    }

    /**
     * Respostas longas (ISO-TP) vêm em linhas numeradas: "008", "0: 41 0C ...", "1: ...".
     * Junta tudo numa linha só. Respostas curtas passam sem alteração.
     */
    fun normalizar(linhas: List<String>): List<String> {
        val quadros = linhas.filter { prefixoQuadro.containsMatchIn(it.trim()) }
        if (quadros.isEmpty()) return linhas
        val ordenados = quadros.sortedBy { it.trim()[0].digitToInt(16) }
        var corpo = ordenados.joinToString("") { it.trim().substring(2).replace(" ", "") }
        val cabecalho = linhas.firstOrNull { l ->
            val t = l.trim()
            t.length == 3 && t.all { ehHex(it) }
        }
        if (cabecalho != null) {
            val n = cabecalho.trim().toInt(16)
            // Faltou algum quadro (acontece com clones): resposta incompleta, não interpretar.
            if (corpo.length < n * 2) corpo = "" else if (corpo.length > n * 2) corpo = corpo.substring(0, n * 2)
        }
        val resto = linhas.filter { it !in quadros && it != cabecalho }
        return listOf(corpo) + resto
    }

    /** Resposta a um PID só: devolve os bytes de dados depois de `41 <pid>`. */
    fun mode01(linhas: List<String>, pid: Int): ByteArray? {
        for (l in normalizar(linhas)) {
            val b = hexBytes(l) ?: continue
            if (b.size >= 2 && b[0] == 0x41.toByte() && (b[1].toInt() and 0xFF) == pid) {
                return b.copyOfRange(2, b.size)
            }
        }
        return null
    }

    /**
     * Resposta a um pedido com vários PIDs: `41 0C aa bb 0D cc ...`.
     * [tamanho] diz quantos bytes de dados cada PID tem; PID desconhecido interrompe a leitura.
     */
    fun mode01Multi(linhas: List<String>, tamanho: (Int) -> Int?): Map<Int, ByteArray> {
        val saida = LinkedHashMap<Int, ByteArray>()
        for (l in normalizar(linhas)) {
            val b = hexBytes(l) ?: continue
            if (b.isEmpty() || b[0] != 0x41.toByte()) continue
            var i = 1
            while (i < b.size) {
                val pid = b[i].toInt() and 0xFF
                val n = tamanho(pid) ?: break
                if (i + 1 + n > b.size) break
                if (!saida.containsKey(pid)) saida[pid] = b.copyOfRange(i + 1, i + 1 + n)
                i += 1 + n
            }
        }
        return saida
    }

    /** Mapa de PIDs suportados (0100, 0120, ...): 4 bytes, o bit mais alto é o PID base+1. */
    fun suportados(base: Int, dados: ByteArray): Set<Int> {
        if (dados.size < 4) return emptySet()
        var v = 0L
        for (i in 0 until 4) v = (v shl 8) or (dados[i].toLong() and 0xFF)
        val out = LinkedHashSet<Int>()
        for (n in 1..32) {
            if (((v shr (32 - n)) and 1L) == 1L) out.add(base + n)
        }
        return out
    }
}
