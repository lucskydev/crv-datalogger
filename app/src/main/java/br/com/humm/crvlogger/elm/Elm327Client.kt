package br.com.humm.crvlogger.elm

import android.os.SystemClock
import br.com.humm.crvlogger.bluetooth.BluetoothTransport
import br.com.humm.crvlogger.debug.DebugLog
import br.com.humm.crvlogger.debug.Stats
import br.com.humm.crvlogger.pid.PidDefinitions
import br.com.humm.crvlogger.pid.hex2
import kotlinx.coroutines.NonCancellable
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.sync.withLock
import kotlinx.coroutines.withContext
import java.io.IOException

/**
 * Cliente ELM327. Somente leitura: envia comandos AT de configuração e pedidos do modo 01.
 * Não há função para modo 04, 08 ou qualquer escrita na ECU.
 */
class Elm327Client(private val transporte: BluetoothTransport) {

    sealed class Resposta {
        class Ok(val linhas: List<String>, val bruto: String, val latenciaMs: Long) : Resposta()
        class Falha(val erro: ElmError, val bruto: String, val latenciaMs: Long) : Resposta()
    }

    class LeituraPid(val dados: ByteArray?, val erro: ElmError?, val latenciaMs: Long)
    class LeituraMulti(val dados: Map<Int, ByteArray>, val erro: ElmError?, val latenciaMs: Long)
    class ResultadoEcu(val ok: Boolean, val protocolo: String)

    private val mutex = Mutex()

    /** Acrescenta o número de respostas esperadas ao PID (ex.: 010C1). */
    @Volatile
    var usarContagem = false

    /** Chamado quando o Bluetooth cai no meio de uma troca. */
    @Volatile
    var aoQueda: (() -> Unit)? = null

    suspend fun enviar(cmd: String, timeoutMs: Long = 2000): Resposta =
        mutex.withLock { enviarSemLock(cmd, timeoutMs) }

    private suspend fun enviarSemLock(cmd: String, timeoutMs: Long): Resposta {
        val t0 = SystemClock.elapsedRealtime()
        DebugLog.log("TX", cmd)
        val bruto: String? = try {
            transporte.trocar(cmd, timeoutMs)
        } catch (e: IOException) {
            val dt = SystemClock.elapsedRealtime() - t0
            DebugLog.log("ERRO", "Bluetooth: ${e.message}")
            aoQueda?.invoke()
            return Resposta.Falha(ElmError.DISCONNECTED, "", dt)
        }
        val dt = SystemClock.elapsedRealtime() - t0
        if (bruto == null) {
            DebugLog.log("RX", "(sem resposta em $dt ms)")
            transporte.ressincronizar()
            return Resposta.Falha(ElmError.TIMEOUT, "", dt)
        }
        val linhas = bruto.replace(">", "")
            .split('\r', '\n')
            .map { it.trim() }
            .filter { it.isNotEmpty() && !it.equals(cmd, ignoreCase = true) }
        DebugLog.log("RX", "${linhas.joinToString(" | ")} ($dt ms)")
        for (l in linhas) {
            val e = classificarLinha(l)
            if (e != null) return Resposta.Falha(e, bruto, dt)
        }
        return Resposta.Ok(linhas.filter { !it.startsWith("SEARCHING", ignoreCase = true) }, bruto, dt)
    }

    /**
     * Lê um PID do modo 01. Se o clone não entender a contagem de respostas ("?"), volta ao envio
     * simples e tenta de novo (modo de compatibilidade), salvo com [permitirRecuo] = false.
     */
    suspend fun lerPid(id: Int, timeoutMs: Long = 1500, permitirRecuo: Boolean = true): LeituraPid {
        val hex = hex2(id)
        val cmd = "01" + hex + if (usarContagem) "1" else ""
        val r = enviar(cmd, timeoutMs)
        return when (r) {
            is Resposta.Falha -> {
                if (r.erro == ElmError.UNKNOWN_CMD && usarContagem && permitirRecuo) {
                    usarContagem = false
                    DebugLog.log("COMPAT", "Clone não aceitou contagem de respostas; usando envio simples")
                    return lerPid(id, timeoutMs, permitirRecuo)
                }
                Stats.registrar(hex, r.erro)
                LeituraPid(null, r.erro, r.latenciaMs)
            }
            is Resposta.Ok -> {
                val dados = ResponseParser.mode01(r.linhas, id)
                if (dados == null) {
                    DebugLog.log("PARSE", "Resposta inesperada para $hex: ${r.linhas.joinToString(" | ")}")
                    Stats.registrar(hex, ElmError.PARSE)
                    LeituraPid(null, ElmError.PARSE, r.latenciaMs)
                } else {
                    Stats.registrar(hex, null)
                    LeituraPid(dados, null, r.latenciaMs)
                }
            }
        }
    }

    /** Pede vários PIDs numa só mensagem (ex.: 010C0D10). */
    suspend fun lerMulti(ids: List<Int>, timeoutMs: Long = 2000): LeituraMulti {
        val cmd = "01" + ids.joinToString("") { hex2(it) }
        val r = enviar(cmd, timeoutMs)
        return when (r) {
            is Resposta.Falha -> {
                Stats.registrar("MULT", r.erro)
                LeituraMulti(emptyMap(), r.erro, r.latenciaMs)
            }
            is Resposta.Ok -> {
                val m = ResponseParser.mode01Multi(r.linhas) { PidDefinitions.bytesDe(it) }
                if (m.isEmpty()) {
                    DebugLog.log("PARSE", "Resposta múltipla inesperada: ${r.linhas.joinToString(" | ")}")
                    Stats.registrar("MULT", ElmError.PARSE)
                    LeituraMulti(emptyMap(), ElmError.PARSE, r.latenciaMs)
                } else {
                    Stats.registrar("MULT", null)
                    LeituraMulti(m, null, r.latenciaMs)
                }
            }
        }
    }

    /** Passos 1 a 3 da inicialização. Devolve (versão do adaptador, tensão de alimentação). */
    suspend fun configurar(): Pair<String, String> {
        val z = enviar("ATZ", 4000)
        if (z is Resposta.Falha) DebugLog.log("AVISO", "ATZ: ${z.erro.rotulo}")
        for (c in listOf("ATE0", "ATL0", "ATS0", "ATH0")) {
            val r = enviar(c)
            if (r is Resposta.Falha) DebugLog.log("AVISO", "$c falhou: ${r.erro.rotulo}")
        }
        val versao = (enviar("ATI") as? Resposta.Ok)?.linhas?.firstOrNull() ?: "?"
        val tensao = (enviar("ATRV") as? Resposta.Ok)?.linhas?.firstOrNull() ?: "?"
        DebugLog.log("ADAPTADOR", "versão=$versao tensão=$tensao")
        return Pair(versao, tensao)
    }

    /**
     * Passos 4 e 5: escolhe o protocolo, confirma que a ECU responde (0100), lê o protocolo
     * encontrado (ATDPN) e liga o tempo adaptativo.
     */
    suspend fun abrirEcu(): ResultadoEcu {
        // Sempre busca automática: nos primeiros testes o ATSP7 fixo falhou e o ATSP0 achou a ECU de primeira.
        if (!tentarEcu("ATSP0")) return ResultadoEcu(false, "")
        val dpn = (enviar("ATDPN") as? Resposta.Ok)?.linhas?.firstOrNull() ?: ""
        val protocolo = dpn.trim().removePrefix("A")
        enviar("ATAT1")
        return ResultadoEcu(true, protocolo)
    }

    private suspend fun tentarEcu(comandoProtocolo: String): Boolean {
        enviar(comandoProtocolo)
        val r = enviar("0100", 12000)
        if (r is Resposta.Ok && ResponseParser.mode01(r.linhas, 0x00) != null) return true
        return false
    }

    /**
     * Diagnóstico: liga os cabeçalhos (ATH1) e pede alguns PIDs, para o log mostrar o endereço de cada
     * ECU que responde. Serve para descobrir qual ECU tem MAF, fuel trims e sensor A/F.
     */
    suspend fun diagnosticoEcus(progresso: (String) -> Unit) {
        DebugLog.log("DIAG", "Início (ATH1: o log mostra o endereço de cada ECU)")
        try {
            enviar("ATH1")
            val pedidos = listOf(
                "0100", "0120", "0140", "0160", "0104", "0105", "0106", "0107",
                "010B", "010C", "010D", "0110", "0124", "0134", "0142",
            )
            for ((i, p) in pedidos.withIndex()) {
                progresso("Diagnóstico ${i + 1}/${pedidos.size}: $p")
                enviar(p, 3000)
            }
        } finally {
            withContext(NonCancellable) { enviar("ATH0") }
            DebugLog.log("DIAG", "Fim")
        }
    }

    /** Lê 0100, 0120, 0140 e 0160 e junta os PIDs declarados pela ECU. */
    suspend fun descobrirSuportados(): Set<Int> {
        val res = LinkedHashSet<Int>()
        for (base in listOf(0x00, 0x20, 0x40, 0x60)) {
            val l = lerPid(base, 3000)
            val d = l.dados
            if (d == null) {
                DebugLog.log("DESCOBERTA", "Sem mapa de PIDs em 01${hex2(base)} (${l.erro?.rotulo})")
                continue
            }
            res.addAll(ResponseParser.suportados(base, d))
        }
        DebugLog.log("DESCOBERTA", "PIDs declarados: " + res.sorted().joinToString(" ") { hex2(it) })
        return res
    }
}
