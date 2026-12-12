package br.com.humm.crvlogger.pid

/**
 * Fila de leitura por prazo (sem Android, testável).
 *
 * Cada PID tem um período-alvo, vindo da taxa do seu grupo. A cada pedido, escolhe os PIDs mais atrasados
 * em relação ao próprio período. Regra do CR-V: a ECU 11 (motor) responde só a uns 30% dos pedidos, então
 * cada pedido leva no máximo um PID "só do motor" ([PidDef.soMotor]) e o resto vem de PIDs que a ECU 1D
 * responde sempre. Assim um pedido nunca é desperdiçado por inteiro.
 */
class PidScheduler(
    private val pids: List<PidDef>,
    inicioMs: Long,
    private val maxPorPedido: Int = 3,
) {
    private val ultimo = HashMap<Int, Long>()
    private val falhas = HashMap<Int, Int>()
    private val bloqueadoAte = HashMap<Int, Long>()

    init {
        for (p in pids) ultimo[p.id] = inicioMs
    }

    private fun periodoMs(p: PidDef): Double = 1000.0 / p.grupo.taxaHz

    private fun atraso(p: PidDef, agora: Long): Double = (agora - ultimo.getValue(p.id)) / periodoMs(p)

    fun proximoPedido(agora: Long): List<PidDef> {
        val ativos = pids.filter { (bloqueadoAte[it.id] ?: 0L) <= agora }
        val escolhidos = ArrayList<PidDef>()
        ativos.filter { it.soMotor }.maxByOrNull { atraso(it, agora) }?.let { escolhidos.add(it) }
        for (p in ativos.filter { !it.soMotor }.sortedByDescending { atraso(it, agora) }) {
            if (escolhidos.size >= maxPorPedido) break
            escolhidos.add(p)
        }
        return escolhidos
    }

    fun ok(id: Int, agora: Long) {
        ultimo[id] = agora
        falhas[id] = 0
    }

    /** Conta uma falha (a ECU respondeu outros PIDs mas não este). Devolve true se o PID foi pausado. */
    fun falhou(id: Int, agora: Long): Boolean {
        val n = (falhas[id] ?: 0) + 1
        if (n >= LIMITE_FALHAS) {
            falhas[id] = 0
            bloqueadoAte[id] = agora + PAUSA_MS
            return true
        }
        falhas[id] = n
        return false
    }

    companion object {
        const val LIMITE_FALHAS = 30
        const val PAUSA_MS = 60_000L
    }
}
