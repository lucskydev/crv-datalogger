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

enum class EstadoConexao(val rotulo: String) {
    DESCONECTADO("Desconectado"),
    CONECTANDO("Conectando"),
    INICIALIZANDO("Inicializando"),
    ECU_SEM_RESPOSTA("ECU sem resposta"),
    ECU_RESPONDENDO("ECU respondendo"),
}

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
        textoTeste.value = p.getString("teste", "") ?: ""
    }

    fun ultimoEndereco(): String? = prefs?.getString("endereco", null)

    fun conectar(dispositivo: BluetoothDevice) {
        if (estado.value != EstadoConexao.DESCONECTADO) return
        prefs?.edit()?.putString("endereco", dispositivo.address)?.apply()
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
                abrirEcuEDescobrir()
            } catch (e: CancellationException) {
                throw e
            } catch (e: Exception) {
                DebugLog.log("ERRO", "Falha ao conectar: ${e.message}")
                transporte.fechar()
                estado.value = EstadoConexao.DESCONECTADO
                mensagem.tryEmit("Falha ao conectar: ${e.message}")
            }
        }
    }

    fun tentarEcuNovamente() {
        if (estado.value != EstadoConexao.ECU_SEM_RESPOSTA) return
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

    private suspend fun abrirEcuEDescobrir() {
        estado.value = EstadoConexao.INICIALIZANDO
        val r = cliente.abrirEcu()
        if (!r.ok) {
            DebugLog.log("EVENTO", "ECU_SEM_RESPOSTA")
            estado.value = EstadoConexao.ECU_SEM_RESPOSTA
            mensagem.tryEmit("ECU sem resposta. Ligue a ignição e tente de novo.")
            return
        }
        info.value = info.value.copy(protocolo = r.protocolo)
        suportados.value = cliente.descobrirSuportados()
        ultimosSuportados = suportados.value
        DebugLog.log("EVENTO", "ECU_VOLTOU / ECU respondendo, protocolo ${r.protocolo}")
        estado.value = EstadoConexao.ECU_RESPONDENDO
    }

    /** Tensão de alimentação (ATRV) a cada 30 s, registrada no log. */
    private fun iniciarTensao() {
        jobTensao?.cancel()
        jobTensao = escopo.launch {
            while (isActive) {
                delay(30_000)
                if (testeRodando.value) continue
                val r = cliente.enviar("ATRV", 2000)
                if (r is Elm327Client.Resposta.Ok) {
                    val v = r.linhas.firstOrNull() ?: continue
                    info.value = info.value.copy(tensao = v)
                    DebugLog.log("TENSAO", "ATRV = $v")
                }
            }
        }
    }

    fun executarTeste() {
        if (estado.value != EstadoConexao.ECU_RESPONDENDO || testeRodando.value) return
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

    fun executarDiagnostico() {
        if (estado.value != EstadoConexao.ECU_RESPONDENDO || testeRodando.value) return
        jobTeste = escopo.launch {
            testeRodando.value = true
            try {
                cliente.diagnosticoEcus { progresso.value = it }
                progresso.value = "Diagnóstico concluído: exporte o log na aba Depuração"
            } catch (e: CancellationException) {
                progresso.value = "Diagnóstico cancelado"
                throw e
            } finally {
                testeRodando.value = false
            }
        }
    }

    fun cancelarTeste() {
        jobTeste?.cancel()
    }

    fun desconectar() {
        jobTeste?.cancel()
        jobTensao?.cancel()
        jobConexao?.cancel()
        transporte.fechar()
        estado.value = EstadoConexao.DESCONECTADO
        suportados.value = emptySet()
        progresso.value = ""
        DebugLog.log("APP", "Desconectado")
    }

    private fun tratarQueda() {
        if (estado.value == EstadoConexao.DESCONECTADO) return
        Stats.registrarQuedaBt()
        DebugLog.log("EVENTO", "BT_CAIU")
        mensagem.tryEmit("Bluetooth caiu. A reconexão automática só entra na versão 0.4.")
        desconectar()
    }
}
