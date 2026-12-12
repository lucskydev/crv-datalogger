package br.com.humm.crvlogger.debug

import br.com.humm.crvlogger.elm.ElmError

/** Contadores por PID: pedidos, respostas OK e cada tipo de erro. */
object Stats {

    private class PorPid {
        var enviados = 0
        var ok = 0
        var noData = 0
        var parse = 0
        var timeouts = 0
        var outros = 0
    }

    private val mapa = LinkedHashMap<String, PorPid>()
    private var quedasBt = 0

    @Synchronized
    fun registrar(chave: String, erro: ElmError?) {
        val p = mapa.getOrPut(chave) { PorPid() }
        p.enviados++
        when (erro) {
            null -> p.ok++
            ElmError.NO_DATA -> p.noData++
            ElmError.PARSE, ElmError.DATA_ERROR -> p.parse++
            ElmError.TIMEOUT -> p.timeouts++
            else -> p.outros++
        }
    }

    @Synchronized
    fun registrarQuedaBt() {
        quedasBt++
    }

    @Synchronized
    fun zerar() {
        mapa.clear()
        quedasBt = 0
    }

    @Synchronized
    fun resumo(): String {
        val sb = StringBuilder()
        sb.append("PID  env   ok  nodata parse tmout outros   (quedas BT: $quedasBt)\n")
        for ((k, p) in mapa) {
            sb.append(
                String.format(
                    "%-4s %4d %4d %6d %5d %5d %6d\n",
                    k, p.enviados, p.ok, p.noData, p.parse, p.timeouts, p.outros,
                ),
            )
        }
        return sb.toString().trimEnd()
    }
}
