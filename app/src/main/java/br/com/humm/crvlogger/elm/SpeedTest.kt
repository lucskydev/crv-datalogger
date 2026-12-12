package br.com.humm.crvlogger.elm

import android.os.SystemClock
import br.com.humm.crvlogger.debug.DebugLog
import br.com.humm.crvlogger.pid.PidDefinitions
import br.com.humm.crvlogger.pid.hex2
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale

class ResultadoTeste(val texto: String, val usarContagem: Boolean)

/**
 * Teste de velocidade do adaptador (seção 6). Roda ~30 s com o carro parado e o motor ligado:
 * A) pedido simples, B) com contagem de respostas, C) três PIDs por pedido, D) seis PIDs por pedido.
 */
class SpeedTest(
    private val cliente: Elm327Client,
    private val suportados: Set<Int>,
    private val progresso: (String) -> Unit,
) {

    private class Fase(
        val nome: String,
        val leituras: Int,
        val erros: Int,
        val segundos: Double,
        val desconhecido: Int,
        val lat: Map<Int, List<Long>>,
    ) {
        val taxa: Double get() = if (segundos > 0) leituras / segundos else 0.0
        val funcionou: Boolean get() = leituras > 0 && erros < leituras
    }

    suspend fun executar(): ResultadoTeste {
        val pids = PidDefinitions.selecionar(suportados)
        if (pids.isEmpty()) {
            return ResultadoTeste("Teste cancelado: a ECU não declarou nenhum PID padrão.", cliente.usarContagem)
        }
        val ids = pids.map { it.id }
        DebugLog.log("TESTE", "Início: " + ids.joinToString(" ") { hex2(it) })

        cliente.usarContagem = false
        val a = faseSimples("A", "pedido simples", ids, 8000)
        cliente.usarContagem = true
        val b = faseSimples("B", "com contagem de respostas", ids, 8000)
        cliente.usarContagem = false
        val c = faseMulti("C", "3 PIDs por pedido", ids, 3, 7000)
        val d = faseMulti("D", "6 PIDs por pedido", ids, 6, 7000)

        val usarContagem = b.funcionou && b.taxa > a.taxa * 1.05
        cliente.usarContagem = usarContagem

        val sb = StringBuilder()
        val data = SimpleDateFormat("yyyy-MM-dd HH:mm:ss", Locale.US).format(Date())
        sb.appendLine("TESTE DE VELOCIDADE $data")
        sb.appendLine("PIDs testados: " + ids.joinToString(" ") { hex2(it) })
        sb.appendLine()
        for (f in listOf(a, b)) {
            sb.appendLine(linhaFase(f))
            for ((id, l) in f.lat) {
                val def = PidDefinitions.porId(id)
                sb.appendLine("   ${hex2(id)} ${(def?.nome ?: "").take(22).padEnd(22)} ${resumoLat(l)}")
            }
        }
        for (f in listOf(c, d)) {
            sb.appendLine(linhaFase(f))
            f.lat[-1]?.let { sb.appendLine("   por pedido: ${resumoLat(it)}") }
        }
        sb.appendLine()

        val fases = listOf(a, b, c, d)
        val melhor = fases.filter { it.funcionou }.maxByOrNull { it.taxa }
        val essencial = pids.filter { it.id !in PidDefinitions.RECUAVEIS }.sumOf { it.grupo.taxaHz }
        val total = pids.sumOf { it.grupo.taxaHz }
        if (melhor == null) {
            sb.appendLine("Nenhum modo funcionou de forma confiável.")
        } else {
            sb.appendLine(String.format(Locale.US, "Melhor modo: %s, %.1f leituras/s", melhor.nome, melhor.taxa))
        }
        sb.appendLine(
            String.format(
                Locale.US,
                "Necessário nas taxas-alvo: %.1f leituras/s (essenciais) e %.1f (com MAP e carga)",
                essencial, total,
            ),
        )
        val veredito = when {
            melhor == null -> "Sem capacidade medida. Verifique a ligação e repita o teste."
            melhor.taxa >= total * 1.2 -> "Capacidade suficiente para todos os PIDs padrão."
            melhor.taxa >= essencial * 1.2 -> "Capacidade só para os essenciais: MAP e carga seriam desligados."
            else -> "Capacidade insuficiente mesmo para os essenciais: será preciso reduzir as taxas."
        }
        sb.appendLine("Conclusão: $veredito")
        sb.appendLine("Contagem de respostas " + if (usarContagem) "ligada" else "desligada")
        sb.appendLine("Pedidos múltiplos: " + (if (c.funcionou) "3 PIDs OK" else "3 PIDs não") + ", " + (if (d.funcionou) "6 PIDs OK" else "6 PIDs não"))

        val texto = sb.toString().trimEnd()
        DebugLog.log("TESTE", "Fim\n$texto")
        return ResultadoTeste(texto, usarContagem)
    }

    private suspend fun faseSimples(letra: String, nome: String, ids: List<Int>, duracaoMs: Long): Fase {
        progresso("Fase $letra: $nome...")
        val lat = LinkedHashMap<Int, MutableList<Long>>()
        for (id in ids) lat[id] = mutableListOf()
        var erros = 0
        var desc = 0
        var i = 0
        val inicio = SystemClock.elapsedRealtime()
        while (SystemClock.elapsedRealtime() - inicio < duracaoMs) {
            val id = ids[i % ids.size]
            i++
            val r = cliente.lerPid(id, permitirRecuo = false)
            if (r.dados != null) {
                lat.getValue(id).add(r.latenciaMs)
            } else {
                erros++
                if (r.erro == ElmError.UNKNOWN_CMD) desc++
                if (r.erro == ElmError.DISCONNECTED) break
            }
            if (desc >= 3 && lat.values.all { it.isEmpty() }) break
        }
        val segundos = (SystemClock.elapsedRealtime() - inicio) / 1000.0
        return Fase("$letra) $nome", lat.values.sumOf { it.size }, erros, segundos, desc, lat)
    }

    private suspend fun faseMulti(letra: String, nome: String, ids: List<Int>, n: Int, duracaoMs: Long): Fase {
        progresso("Fase $letra: $nome...")
        // Completa o último grupo com PIDs do início, para todos os pedidos terem o mesmo tamanho.
        val grupos = ids.chunked(n).map { g -> if (g.size < n && ids.size >= n) g + ids.take(n - g.size) else g }
        val lista = mutableListOf<Long>()
        var leituras = 0
        var erros = 0
        var desc = 0
        var i = 0
        val inicio = SystemClock.elapsedRealtime()
        while (SystemClock.elapsedRealtime() - inicio < duracaoMs) {
            val g = grupos[i % grupos.size]
            i++
            val r = cliente.lerMulti(g, 800)
            // PID sem resposta (ex.: A/F, que só uma ECU tem) não invalida o pedido inteiro.
            if (r.erro == null && r.dados.isNotEmpty()) {
                leituras += r.dados.size
                lista.add(r.latenciaMs)
            } else {
                erros++
                if (r.erro == ElmError.UNKNOWN_CMD) desc++
                if (r.erro == ElmError.DISCONNECTED) break
                if (erros >= 5 && leituras == 0) break
            }
        }
        val segundos = (SystemClock.elapsedRealtime() - inicio) / 1000.0
        return Fase("$letra) $nome", leituras, erros, segundos, desc, mapOf(-1 to lista))
    }

    private fun linhaFase(f: Fase): String =
        String.format(
            Locale.US,
            "Fase %s: %d leituras, %d erros, %.1f leituras/s",
            f.nome, f.leituras, f.erros, f.taxa,
        )

    private fun resumoLat(l: List<Long>): String {
        if (l.isEmpty()) return "sem leituras"
        val s = l.sorted()
        val mediana = if (s.size % 2 == 1) s[s.size / 2].toDouble() else (s[s.size / 2 - 1] + s[s.size / 2]) / 2.0
        val p95 = s[((s.size * 95 + 99) / 100 - 1).coerceIn(0, s.size - 1)]
        return String.format(Locale.US, "n=%d média %.0f ms mediana %.0f p95 %d", s.size, l.average(), mediana, p95)
    }
}
