package br.com.humm.crvlogger

import android.annotation.SuppressLint
import android.bluetooth.BluetoothDevice
import android.content.Context
import android.content.SharedPreferences
import br.com.humm.crvlogger.bluetooth.BluetoothTransport
import br.com.humm.crvlogger.debug.DebugLog
import br.com.humm.crvlogger.debug.Stats
import br.com.humm.crvlogger.elm.Elm327Client
import br.com.humm.crvlogger.elm.SpeedTest
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableSharedFlow
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.isActive
import kotlinx.coroutines.launch
import android.os.SystemClock
import br.com.humm.crvlogger.elm.ElmError
import br.com.humm.crvlogger.pid.PidDef
import br.com.humm.crvlogger.pid.PidDefinitions
import br.com.humm.crvlogger.pid.PidScheduler
import br.com.humm.crvlogger.record.MetaWriter
import br.com.humm.crvlogger.record.Recorder
import br.com.humm.crvlogger.ui.Exportador
import kotlinx.coroutines.NonCancellable
import kotlinx.coroutines.withContext
import java.io.File
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale

enum class EstadoConexao(val rotulo: String) {
    DESCONECTADO("Desconectado"),
    CONECTANDO("Conectando"),
    INICIALIZANDO("Inicializando"),
    ECU_SEM_RESPOSTA("ECU sem resposta"),
    ECU_RESPONDENDO("ECU respondendo"),
}

/** Último valor lido de um PID durante a gravação. */
class Leitura(val pid: PidDef, val valor: Double, val quandoMs: Long, val suspeita: Boolean)

data class ResumoGravacao(
    val segundos: Double = 0.0,
    val linhas: Int = 0,
    val bytes: Long = 0,
    val leiturasPorSeg: Double = 0.0,
    val semResposta: Int = 0,
)

data class AdaptadorInfo(
    val nome: String = "",
    val endereco: String = "",
    val versao: String = "",
    val tensao: String = "",
    val protocolo: String = "",
)

/**
 * Estado único do app na versão 0.1. Vive no processo, então a interface pode ser fechada e reaberta
 * sem perder a conexão (o serviço em primeiro plano só chega na versão 0.4).
 */
@SuppressLint("MissingPermission")
object Session {
    private val escopo = CoroutineScope(SupervisorJob() + Dispatchers.Main)
    private val transporte = BluetoothTransport()
    val cliente = Elm327Client(transporte)

    val estado = MutableStateFlow(EstadoConexao.DESCONECTADO)

    /** Última lista de PIDs declarados; continua disponível para exportar depois de desconectar. */
    @Volatile
    var ultimosSuportados: Set<Int> = emptySet()

    val gravando = MutableStateFlow(false)
    val valores = MutableStateFlow<Map<Int, Leitura>>(emptyMap())
    val resumoGravacao = MutableStateFlow(ResumoGravacao())

    @Volatile
    var ultimaGravacao: File? = null
    private var jobGravacao: Job? = null
    private var gravador: Recorder? = null
    private var appCtx: Context? = null
    private var jobAuto: Job? = null

    /** Grava sozinho quando a ECU responde; só um "Parar gravação" manual desliga, até reconectar ou tocar em Iniciar. */
    @Volatile
    private var autoGravar = true
    val info = MutableStateFlow(AdaptadorInfo())
    val suportados = MutableStateFlow<Set<Int>>(emptySet())
    val testeRodando = MutableStateFlow(false)
    val progresso = MutableStateFlow("")
    val textoTeste = MutableStateFlow("")
    val mensagem = MutableSharedFlow<String>(extraBufferCapacity = 8)

    private var jobConexao: Job? = null
    private var jobTeste: Job? = null
    private var jobTensao: Job? = null
    private var prefs: SharedPreferences? = null

    init {
        cliente.aoQueda = { escopo.launch { tratarQueda() } }
    }

    fun iniciar(ctx: Context) {
        if (prefs != null) return
        val p = ctx.applicationContext.getSharedPreferences("crv", Context.MODE_PRIVATE)
        prefs = p
        appCtx = ctx.applicationContext
        DebugLog.iniciarArquivo(ctx.filesDir)
        ultimaGravacao = File(ctx.filesDir, "gravacoes").listFiles()
            ?.filter { it.isDirectory }?.maxByOrNull { it.name }
        textoTeste.value = p.getString("teste", "") ?: ""
    }

    fun ultimoEndereco(): String? = prefs?.getString("endereco", null)

    fun conectar(dispositivo: BluetoothDevice) {
        if (estado.value != EstadoConexao.DESCONECTADO) return
        prefs?.edit()?.putString("endereco", dispositivo.address)?.apply()
        autoGravar = true
        jobConexao = escopo.launch {
            try {
                estado.value = EstadoConexao.CONECTANDO
                info.value = AdaptadorInfo(nome = dispositivo.name ?: "?", endereco = dispositivo.address)
                DebugLog.log("APP", "Conectando a ${dispositivo.name} ${dispositivo.address}")
                transporte.conectar(dispositivo)
                estado.value = EstadoConexao.INICIALIZANDO
                val (versao, tensao) = cliente.configurar()
                info.value = info.value.copy(versao = versao, tensao = tensao)
                iniciarTensao()
                appCtx?.let { GravacaoService.iniciar(it) }
                iniciarAuto()
                abrirEcuEDescobrir()
            } catch (e: CancellationException) {
                throw e
            } catch (e: Exception) {
                DebugLog.log("ERRO", "Falha ao conectar: ${e.message}")
                transporte.fechar()
                estado.value = EstadoConexao.DESCONECTADO
                mensagem.tryEmit("Falha ao conectar (${e.message}). Se repetir, tire o adaptador do conector OBD e coloque de novo.")
            }
        }
    }

    fun tentarEcuNovamente() {
        if (estado.value != EstadoConexao.ECU_SEM_RESPOSTA || gravando.value) return
        jobConexao = escopo.launch {
            try {
                abrirEcuEDescobrir()
            } catch (e: CancellationException) {
                throw e
            } catch (e: Exception) {
                DebugLog.log("ERRO", "Falha ao falar com a ECU: ${e.message}")
                estado.value = EstadoConexao.ECU_SEM_RESPOSTA
            }
        }
    }

    private suspend fun abrirEcuEDescobrir(avisar: Boolean = true) {
        estado.value = EstadoConexao.INICIALIZANDO
        var r = cliente.abrirEcu()
        var tentativa = 1
        while (!r.ok && tentativa < 3) {
            // A primeira busca de protocolo às vezes falha logo depois de ligar a ignição.
            DebugLog.log("AVISO", "ECU sem resposta (tentativa $tentativa de 3); tentando de novo")
            delay(2500)
            tentativa++
            r = cliente.abrirEcu()
        }
        if (!r.ok) {
            DebugLog.log("EVENTO", "ECU_SEM_RESPOSTA")
            estado.value = EstadoConexao.ECU_SEM_RESPOSTA
            if (avisar) mensagem.tryEmit("ECU sem resposta. Ligue a ignição e tente de novo.")
            return
        }
        info.value = info.value.copy(protocolo = r.protocolo)
        suportados.value = cliente.descobrirSuportados()
        ultimosSuportados = suportados.value
        DebugLog.log("EVENTO", "ECU_VOLTOU / ECU respondendo, protocolo ${r.protocolo}")
        estado.value = EstadoConexao.ECU_RESPONDENDO
    }

    /**
     * Gravação automática: com a ECU respondendo, começa a gravar; com a ECU muda (ignição desligada), tenta de
     * novo a cada 15 s e recomeça uma gravação nova quando ela volta.
     */
    private fun iniciarAuto() {
        jobAuto?.cancel()
        jobAuto = escopo.launch {
            while (isActive) {
                delay(2000)
                if (!autoGravar || testeRodando.value || gravando.value) continue
                when (estado.value) {
                    EstadoConexao.ECU_RESPONDENDO -> {
                        DebugLog.log("REC", "Início automático")
                        iniciarGravacao()
                    }
                    EstadoConexao.ECU_SEM_RESPOSTA -> {
                        delay(15_000)
                        if (autoGravar && !gravando.value && !testeRodando.value &&
                            estado.value == EstadoConexao.ECU_SEM_RESPOSTA
                        ) {
                            try {
                                abrirEcuEDescobrir(avisar = false)
                            } catch (e: CancellationException) {
                                throw e
                            } catch (e: Exception) {
                                estado.value = EstadoConexao.ECU_SEM_RESPOSTA
                            }
                        }
                    }
                    else -> {}
                }
            }
        }
    }

    /** Tensão de alimentação (ATRV) a cada 30 s, registrada no log. */
    private fun iniciarTensao() {
        jobTensao?.cancel()
        jobTensao = escopo.launch {
            while (isActive) {
                delay(30_000)
                if (testeRodando.value || gravando.value) continue
                val r = cliente.enviar("ATRV", 2000)
                if (r is Elm327Client.Resposta.Ok) {
                    val v = r.linhas.firstOrNull()?.takeIf { Regex("""\d{1,2}(\.\d)?V""").matches(it) } ?: continue
                    info.value = info.value.copy(tensao = v)
                    DebugLog.log("TENSAO", "ATRV = $v")
                }
            }
        }
    }

    fun executarTeste() {
        if (estado.value != EstadoConexao.ECU_RESPONDENDO || testeRodando.value || gravando.value) return
        jobTeste = escopo.launch {
            testeRodando.value = true
            val anterior = cliente.usarContagem
            try {
                val teste = SpeedTest(cliente, suportados.value) { progresso.value = it }
                val res = teste.executar()
                textoTeste.value = res.texto
                prefs?.edit()?.putString("teste", res.texto)?.apply()
                cliente.usarContagem = res.usarContagem
                progresso.value = "Teste concluído"
            } catch (e: CancellationException) {
                cliente.usarContagem = anterior
                progresso.value = "Teste cancelado"
                throw e
            } finally {
                testeRodando.value = false
            }
        }
    }

    fun iniciarGravacao() {
        val ctx = appCtx ?: return
        if (estado.value != EstadoConexao.ECU_RESPONDENDO || testeRodando.value || gravando.value) return
        val pids = PidDefinitions.selecionar(suportados.value)
        if (pids.isEmpty()) {
            mensagem.tryEmit("A ECU não declarou PIDs padrão.")
            return
        }
        val base = SimpleDateFormat("yyyy-MM-dd_HH-mm-ss", Locale.US).format(Date())
        val dir = File(File(ctx.filesDir, "gravacoes"), base)
        val rec = try {
            Recorder(dir, base) { SystemClock.elapsedRealtime() }
        } catch (e: Exception) {
            mensagem.tryEmit("Não foi possível criar os arquivos: ${e.message}")
            return
        }
        autoGravar = true
        gravador = rec
        val comGps = Gps.iniciar(ctx)
        rec.fontePosicao = { Gps.posicao() }
        GravacaoService.iniciar(ctx)
        DebugLog.log("REC", if (comGps) "GPS ligado" else "GPS desligado (sem permissão de localização)")
        valores.value = emptyMap()
        resumoGravacao.value = ResumoGravacao()
        gravando.value = true
        cliente.silencioso = true
        DebugLog.log("REC", "Início: " + pids.joinToString(" ") { it.hex })
        jobGravacao = escopo.launch {
            val inicioReal = System.currentTimeMillis()
            try {
                laco(rec, pids)
            } finally {
                withContext(NonCancellable) { finalizar(ctx, rec, pids, inicioReal) }
                cliente.silencioso = false
                Gps.parar()
                gravador = null
                ultimaGravacao = dir
                gravando.value = false
            }
        }
    }

    fun pararGravacao() {
        autoGravar = false
        mensagem.tryEmit("Gravação automática pausada. Toque em Iniciar gravação para voltar.")
        jobGravacao?.cancel()
    }

    private suspend fun CoroutineScope.laco(rec: Recorder, pids: List<PidDef>) {
        val inicio = SystemClock.elapsedRealtime()
        val sched = PidScheduler(pids, inicio)
        val atuais = HashMap<Int, Leitura>()
        var ultimoFlush = inicio
        var leiturasJanela = 0
        var leituras = 0
        var vazios = 0
        var semResposta = 0
        var ultimoLog = inicio
        while (isActive) {
            val agora = SystemClock.elapsedRealtime()
            val pedido = sched.proximoPedido(agora)
            if (pedido.isEmpty()) {
                delay(500)
                continue
            }
            val r = cliente.lerMulti(pedido.map { it.id }, 800)
            val t = SystemClock.elapsedRealtime()
            if (r.erro == ElmError.DISCONNECTED) break // tratarQueda() cuida do resto
            if (r.dados.isEmpty()) {
                semResposta++
                vazios++
                if (r.erro == ElmError.UNABLE_TO_CONNECT || vazios >= 25) {
                    if (!esperarEcu(rec)) {
                        rec.evento("PARADA_AUTO", "AUTO", "ECU muda por ${ESPERA_MAX_MS / 1000} s (ignição desligada?)")
                        DebugLog.log("REC", "Parada automática: ECU sem resposta por ${ESPERA_MAX_MS / 1000} s")
                        break
                    }
                    vazios = 0
                }
            } else {
                vazios = 0
                for (p in pedido) {
                    val v = r.dados[p.id]?.let { p.decodeBytes(it) }
                    if (v == null) {
                        if (sched.falhou(p.id, t)) {
                            rec.evento("PID_PAUSADO", "AUTO", p.hex)
                            DebugLog.log("REC", "PID ${p.hex} sem resposta há muito tempo: pausado por 60 s")
                        }
                    } else {
                        val susp = rec.leitura(p, v)
                        sched.ok(p.id, t)
                        atuais[p.id] = Leitura(p, v, t, susp)
                        leituras++
                        leiturasJanela++
                    }
                }
            }
            if (t - ultimoFlush >= 1000) {
                Gps.atual()?.let { g ->
                    if (g.hasSpeed()) rec.extra("Velocidade GPS", "km/h", g.speed * 3.6)
                    if (g.hasAltitude()) rec.extra("Altitude GPS", "m", g.altitude)
                }
                withContext(Dispatchers.IO) { rec.flush() }
                val janela = (t - ultimoFlush) / 1000.0
                resumoGravacao.value = ResumoGravacao(
                    (t - inicio) / 1000.0, rec.linhas, rec.tamanho(), leiturasJanela / janela, semResposta,
                )
                valores.value = atuais.toMap()
                leiturasJanela = 0
                ultimoFlush = t
                if (t - ultimoLog >= 10_000) {
                    DebugLog.log("REC", "t=${(t - inicio) / 1000}s linhas=${rec.linhas} leituras=$leituras sem_resposta=$semResposta")
                    ultimoLog = t
                }
            }
        }
    }

    /** ECU parou de responder: pausa a fila e tenta reabrir a cada 3 s. */
    /** Devolve true quando a ECU voltou e false se passou de [ESPERA_MAX_MS] sem resposta (carro desligado). */
    private suspend fun CoroutineScope.esperarEcu(rec: Recorder): Boolean {
        rec.evento("ECU_SEM_RESPOSTA", "AUTO")
        DebugLog.log("EVENTO", "ECU_SEM_RESPOSTA (gravação em espera)")
        estado.value = EstadoConexao.ECU_SEM_RESPOSTA
        val desde = SystemClock.elapsedRealtime()
        while (isActive) {
            delay(3000)
            if (cliente.abrirEcu().ok) break
            if (SystemClock.elapsedRealtime() - desde >= ESPERA_MAX_MS) return false
        }
        if (isActive) {
            estado.value = EstadoConexao.ECU_RESPONDENDO
            rec.evento("ECU_VOLTOU", "AUTO")
            DebugLog.log("EVENTO", "ECU_VOLTOU")
        }
        return true
    }

    private suspend fun finalizar(ctx: Context, rec: Recorder, pids: List<PidDef>, inicioReal: Long) =
        withContext(Dispatchers.IO) {
            val fimReal = System.currentTimeMillis()
            rec.fechar()
            try {
                File(rec.dir, "${rec.base}_debug.log").writeText(Exportador.montar(ctx, false), Charsets.UTF_8)
            } catch (e: Exception) {
                DebugLog.log("ERRO", "debug.log: ${e.message}")
            }
            try {
                val versao = try {
                    ctx.packageManager.getPackageInfo(ctx.packageName, 0).versionName ?: "?"
                } catch (e: Exception) {
                    "?"
                }
                MetaWriter.gravar(
                    rec.dir, rec.base, versao, inicioReal, fimReal, info.value,
                    ultimosSuportados, pids, rec.resumo(), rec.linhas, textoTeste.value,
                )
            } catch (e: Exception) {
                DebugLog.log("ERRO", "meta.json: ${e.message}")
            }
            DebugLog.log("REC", "Fim: ${rec.linhas} linhas em ${rec.dir.name}")
        }

    fun executarDiagnostico() {
        if (estado.value != EstadoConexao.ECU_RESPONDENDO || testeRodando.value || gravando.value) return
        jobTeste = escopo.launch {
            testeRodando.value = true
            try {
                cliente.diagnosticoEcus { progresso.value = it }
                progresso.value = "Diagnóstico concluído: exporte o log na aba Depuração"
            } catch (e: CancellationException) {
                progresso.value = "Diagnóstico cancelado"
                throw e
            } finally {
                // Medido nas gravações 0.2.1 e 0.3.0: depois do diagnóstico o adaptador ficava mudo mesmo com os
                // ATxx de restauração aceitos. Reinicia por completo (ATZ + ATSP0) antes de liberar a gravação.
                withContext(NonCancellable) {
                    try {
                        if (estado.value != EstadoConexao.DESCONECTADO) {
                            cliente.configurar()
                            DebugLog.log("DIAG", "Adaptador reiniciado: " + if (cliente.abrirEcu().ok) "ECU respondendo" else "ECU sem resposta")
                        }
                    } catch (_: Exception) {
                    }
                }
                testeRodando.value = false
            }
        }
    }

    fun cancelarTeste() {
        jobTeste?.cancel()
    }

    fun desconectar() {
        jobGravacao?.cancel()
        jobTeste?.cancel()
        jobTensao?.cancel()
        jobAuto?.cancel()
        jobConexao?.cancel()
        transporte.fechar()
        appCtx?.let { GravacaoService.parar(it) }
        estado.value = EstadoConexao.DESCONECTADO
        suportados.value = emptySet()
        progresso.value = ""
        DebugLog.log("APP", "Desconectado")
    }

    private fun tratarQueda() {
        if (estado.value == EstadoConexao.DESCONECTADO) return
        Stats.registrarQuedaBt()
        DebugLog.log("EVENTO", "BT_CAIU")
        gravador?.evento("BT_CAIU", "AUTO")
        mensagem.tryEmit("Bluetooth caiu. A reconexão automática só entra na versão 0.4.")
        desconectar()
    }

    private companion object {
        const val ESPERA_MAX_MS = 60_000L
    }
}
