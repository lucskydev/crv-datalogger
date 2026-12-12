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

    /** Durante a gravação, só registra no log de depuração o que for erro (o log não estoura em 1 h). */
    @Volatile
    var silencioso = false

    /** Chamado quando o Bluetooth cai no meio de uma troca. */
    @Volatile
    var aoQueda: (() -> Unit)? = null

    suspend fun enviar(cmd: String, timeoutMs: Long = 2000): Resposta =
        mutex.withLock { enviarSemLock(cmd, timeoutMs) }

    private suspend fun enviarSemLock(cmd: String, timeoutMs: Long): Resposta {
        val t0 = SystemClock.elapsedRealtime()
        if (!silencioso) DebugLog.log("TX", cmd)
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
            if (silencioso) DebugLog.log("TX", cmd)
            DebugLog.log("RX", "(sem resposta em $dt ms)")
            transporte.ressincronizar()
            return Resposta.Falha(ElmError.TIMEOUT, "", dt)
        }
        val linhas = bruto.replace(">", "")
            .split('\r', '\n')
            .map { it.trim() }
            .filter { it.isNotEmpty() && !it.equals(cmd, ignoreCase = true) }
        val erro = linhas.firstNotNullOfOrNull { classificarLinha(it) }
        if (!silencioso || erro != null) {
            if (silencioso) DebugLog.log("TX", cmd)
            DebugLog.log("RX", "${linhas.joinToString(" | ")} ($dt ms)")
        }
        if (erro != null) return Resposta.Falha(erro, bruto, dt)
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
     * Diagnóstico: com os cabeçalhos ligados (ATH1), fixa o prazo de resposta (ATAT0, ATST64) e consulta
     * cada ECU separadamente pelo endereço físico (ATSH + ATCRA). Mostra qual ECU tem cada PID.
     */
    suspend fun diagnosticoEcus(progresso: (String) -> Unit) {
        DebugLog.log("DIAG", "Início (endereço físico por ECU, prazo fixo de 400 ms)")
        val ecus = listOf("11", "1D")
        val pedidos = listOf(
            "0100", "0120", "0140", "0160", "0104", "0105", "0106", "0107", "010B", "010C", "010D",
            "010E", "010F", "0110", "0111", "011F", "0124", "0133", "0134", "013C", "0142",
        )
        try {
            enviar("ATH1")
            enviar("ATAT0")
            enviar("ATST64")
            for ((n, ecu) in ecus.withIndex()) {
                DebugLog.log("DIAG", "--- ECU $ecu ---")
                enviar("ATSHDA${ecu}F1")
                enviar("ATCRA18DAF1$ecu")
                for ((i, p) in pedidos.withIndex()) {
                    progresso("Diagnóstico ECU $ecu (${n + 1}/${ecus.size}): ${i + 1}/${pedidos.size}")
                    enviar(p, 3000)
                }
            }
        } finally {
            withContext(NonCancellable) {
                for (c in listOf("ATCRA", "ATSHDB33F1", "ATST32", "ATAT1", "ATH0")) enviar(c)
            }
            DebugLog.log("DIAG", "Fim")
        }
    }

    /** Lê 0100, 0120, 0140 e 0160 e junta os PIDs declarados pela ECU. */
    suspend fun descobrirSuportados(): Set<Int> {
        val res = LinkedHashSet<Int>()
        var base = 0x00
        while (base <= 0x60) {
            // A ECU 11 (motor) responde só a parte dos pedidos: repete e junta os mapas de todas as respostas.
            var achou = false
            for (tentativa in 1..8) {
                val r = enviar("01" + hex2(base), 3000)
                if (r !is Resposta.Ok) continue
                for (linha in r.linhas) {
                    val d = ResponseParser.mode01(listOf(linha), base) ?: continue
                    res.addAll(ResponseParser.suportados(base, d))
                    achou = true
                }
            }
            Stats.registrar(hex2(base), if (achou) null else ElmError.NO_DATA)
            if (!achou) DebugLog.log("DESCOBERTA", "Sem mapa de PIDs em 01${hex2(base)}")
            if ((base + 0x20) !in res) break
            base += 0x20
        }
        DebugLog.log("DESCOBERTA", "PIDs declarados: " + res.sorted().joinToString(" ") { hex2(it) })
        return res
    }
}
