package br.com.humm.crvlogger.elm

/** Erros reconhecidos nas respostas do ELM327 (seção 5 do projeto). */
enum class ElmError(val rotulo: String) {
    NO_DATA("NO DATA"),
    UNABLE_TO_CONNECT("UNABLE TO CONNECT"),
    BUS_ERROR("ERRO DE BARRAMENTO"),
    DATA_ERROR("DATA ERROR"),
    UNKNOWN_CMD("COMANDO NÃO ENTENDIDO"),
    STOPPED("STOPPED"),
    TIMEOUT("TIMEOUT"),
    PARSE("ERRO DE PARSE"),
    DISCONNECTED("BLUETOOTH CAIU"),
}

/** Classifica uma linha de resposta. Devolve null se a linha não é um erro. */
fun classificarLinha(linha: String): ElmError? {
    val l = linha.trim().uppercase()
    return when {
        l == "?" -> ElmError.UNKNOWN_CMD
        l.contains("NO DATA") -> ElmError.NO_DATA
        l.contains("UNABLE TO CONNECT") -> ElmError.UNABLE_TO_CONNECT
        l.contains("BUS INIT") && l.contains("ERROR") -> ElmError.BUS_ERROR
        l.contains("CAN ERROR") || l.contains("BUS ERROR") ||
            l.contains("BUS BUSY") || l.contains("FB ERROR") -> ElmError.BUS_ERROR
        l.contains("BUFFER FULL") || l.contains("DATA ERROR") -> ElmError.DATA_ERROR
        l.contains("STOPPED") -> ElmError.STOPPED
        else -> null
    }
}
