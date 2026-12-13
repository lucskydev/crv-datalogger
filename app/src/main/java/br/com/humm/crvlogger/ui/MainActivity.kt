package br.com.humm.crvlogger.ui

import android.Manifest
import android.annotation.SuppressLint
import android.app.Activity
import android.app.AlertDialog
import android.bluetooth.BluetoothDevice
import android.bluetooth.BluetoothManager
import android.content.Context
import android.content.pm.PackageManager
import android.os.Bundle
import android.os.SystemClock
import android.view.View
import android.widget.ArrayAdapter
import android.widget.Toast
import java.util.Locale
import br.com.humm.crvlogger.AdaptadorInfo
import br.com.humm.crvlogger.EstadoConexao
import br.com.humm.crvlogger.R
import br.com.humm.crvlogger.Session
import br.com.humm.crvlogger.databinding.ActivityMainBinding
import br.com.humm.crvlogger.debug.DebugLog
import br.com.humm.crvlogger.debug.Stats
import br.com.humm.crvlogger.pid.PidDefinitions
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.cancel
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch

@SuppressLint("MissingPermission")
class MainActivity : Activity() {

    private lateinit var b: ActivityMainBinding
    private val ui = CoroutineScope(SupervisorJob() + Dispatchers.Main)
    private var dispositivos: List<BluetoothDevice> = emptyList()
    private var consolePausado = false

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        Session.iniciar(this)
        if (checkSelfPermission(Manifest.permission.ACCESS_FINE_LOCATION) != PackageManager.PERMISSION_GRANTED) {
            requestPermissions(arrayOf(Manifest.permission.ACCESS_FINE_LOCATION), REQ_GPS_INICIAL)
        }
        b = ActivityMainBinding.inflate(layoutInflater)
        setContentView(b.root)

        b.btnAbaConexao.setOnClickListener { mostrarAba(0) }
        b.btnAbaGravacao.setOnClickListener { mostrarAba(1) }
        b.btnAbaDebug.setOnClickListener { mostrarAba(2) }

        b.btnConectar.setOnClickListener {
            when (Session.estado.value) {
                EstadoConexao.DESCONECTADO -> {
                    val i = b.spDispositivos.selectedItemPosition
                    if (i in dispositivos.indices) {
                        Session.conectar(dispositivos[i])
                    } else {
                        toast("Pareie o adaptador nas configurações de Bluetooth do Android.")
                    }
                }
                EstadoConexao.ECU_SEM_RESPOSTA -> Session.tentarEcuNovamente()
                else -> {}
            }
        }
        b.btnDesconectar.setOnClickListener { Session.desconectar() }
        b.btnDiagnostico.setOnClickListener {
            AlertDialog.Builder(this)
                .setTitle("Diagnóstico de ECUs")
                .setMessage("Pede alguns PIDs com os cabeçalhos ligados, para ver quais ECUs respondem. Leva cerca de 10 s. Use com o carro parado.")
                .setPositiveButton("Iniciar") { _, _ -> Session.executarDiagnostico() }
                .setNegativeButton("Cancelar", null)
                .show()
        }
        b.btnTeste.setOnClickListener {
            if (Session.testeRodando.value) {
                Session.cancelarTeste()
            } else {
                AlertDialog.Builder(this)
                    .setTitle("Teste de velocidade")
                    .setMessage("Dura cerca de 30 s. O motor deve estar ligado e o carro parado. Continuar?")
                    .setPositiveButton("Iniciar") { _, _ -> Session.executarTeste() }
                    .setNegativeButton("Cancelar", null)
                    .show()
            }
        }

        b.btnPausar.setOnClickListener {
            consolePausado = !consolePausado
            b.btnPausar.text = if (consolePausado) "Retomar" else "Pausar"
            if (!consolePausado) atualizarConsole()
        }
        b.btnLimpar.setOnClickListener {
            DebugLog.limpar()
            Stats.zerar()
            atualizarConsole()
        }
        b.btnExportar.setOnClickListener { exportar() }
        b.btnGravar.setOnClickListener {
            if (Session.gravando.value) {
                Session.pararGravacao()
            } else if (checkSelfPermission(Manifest.permission.ACCESS_FINE_LOCATION) != PackageManager.PERMISSION_GRANTED) {
                requestPermissions(arrayOf(Manifest.permission.ACCESS_FINE_LOCATION), REQ_GPS)
            } else {
                Session.iniciarGravacao()
            }
        }
        b.btnCopiar.setOnClickListener { copiarGravacao() }

        ui.launch { Session.estado.collect { atualizarBotoes() } }
        ui.launch { Session.testeRodando.collect { atualizarBotoes() } }
        ui.launch { Session.info.collect { b.tvAdaptador.text = textoInfo(it) } }
        ui.launch { Session.suportados.collect { b.tvPids.text = textoPids(it) } }
        ui.launch { Session.progresso.collect { b.tvProgresso.text = it } }
        ui.launch { Session.textoTeste.collect { b.tvTeste.text = it } }
        ui.launch { Session.mensagem.collect { toast(it) } }
        ui.launch {
            Session.gravando.collect {
                atualizarBotoes()
                atualizarGravacao()
            }
        }
        ui.launch {
            while (true) {
                atualizarGravacao()
                delay(1000)
            }
        }
        ui.launch {
            DebugLog.versao.collect {
                atualizarConsole()
                delay(250)
            }
        }
    }

    override fun onResume() {
        super.onResume()
        carregarDispositivos()
    }

    override fun onDestroy() {
        ui.cancel()
        super.onDestroy()
    }

    private fun mostrarAba(aba: Int) {
        b.painelConexao.visibility = if (aba == 0) View.VISIBLE else View.GONE
        b.painelGravacao.visibility = if (aba == 1) View.VISIBLE else View.GONE
        b.painelDebug.visibility = if (aba == 2) View.VISIBLE else View.GONE
        if (aba == 2) atualizarConsole()
        if (aba == 1) atualizarGravacao()
    }

    private fun carregarDispositivos() {
        if (Session.estado.value != EstadoConexao.DESCONECTADO) return
        val adaptador = (getSystemService(Context.BLUETOOTH_SERVICE) as BluetoothManager).adapter
        if (adaptador == null || !adaptador.isEnabled) {
            dispositivos = emptyList()
            b.spDispositivos.adapter = null
            toast("Ative o Bluetooth do telefone.")
            return
        }
        dispositivos = adaptador.bondedDevices.sortedBy { it.name ?: "" }
        val nomes = dispositivos.map { "${it.name} (${it.address})" }
        val adp = ArrayAdapter(this, android.R.layout.simple_spinner_item, nomes)
        adp.setDropDownViewResource(android.R.layout.simple_spinner_dropdown_item)
        b.spDispositivos.adapter = adp
        val salvo = Session.ultimoEndereco()
        var idx = dispositivos.indexOfFirst { it.address == salvo }
        if (idx < 0) idx = dispositivos.indexOfFirst { (it.name ?: "").contains("OBD", ignoreCase = true) }
        if (idx >= 0) b.spDispositivos.setSelection(idx)
    }

    private fun atualizarBotoes() {
        val estado = Session.estado.value
        val teste = Session.testeRodando.value
        b.tvEstado.text = estado.rotulo
        b.tvEstado.setTextColor(
            getColor(
                when (estado) {
                    EstadoConexao.ECU_RESPONDENDO -> R.color.ok
                    EstadoConexao.ECU_SEM_RESPOSTA -> R.color.erro
                    EstadoConexao.DESCONECTADO -> R.color.cinza
                    else -> R.color.aviso
                },
            ),
        )
        b.btnConectar.isEnabled = estado == EstadoConexao.DESCONECTADO || estado == EstadoConexao.ECU_SEM_RESPOSTA
        b.btnConectar.text = when (estado) {
            EstadoConexao.DESCONECTADO -> "Conectar"
            EstadoConexao.ECU_SEM_RESPOSTA -> "Tentar ECU novamente"
            EstadoConexao.ECU_RESPONDENDO -> "Conectado"
            else -> "Aguarde..."
        }
        b.btnDesconectar.isEnabled = estado != EstadoConexao.DESCONECTADO
        b.btnTeste.isEnabled = estado == EstadoConexao.ECU_RESPONDENDO && !Session.gravando.value
        b.btnTeste.text = if (teste) "Cancelar" else "Teste de velocidade"
        b.btnDiagnostico.isEnabled = estado == EstadoConexao.ECU_RESPONDENDO && !teste && !Session.gravando.value
        val gravando = Session.gravando.value
        b.btnGravar.isEnabled = gravando || (estado == EstadoConexao.ECU_RESPONDENDO && !teste)
        b.btnGravar.text = if (gravando) "Parar gravação" else "Iniciar gravação"
        b.spDispositivos.isEnabled = estado == EstadoConexao.DESCONECTADO
    }

    private fun nomeProtocolo(p: String): String = when (p) {
        "1" -> "1 (SAE J1850 PWM)"
        "2" -> "2 (SAE J1850 VPW)"
        "3" -> "3 (ISO 9141-2)"
        "4" -> "4 (ISO 14230-4 KWP, 5 baud)"
        "5" -> "5 (ISO 14230-4 KWP, rápido)"
        "6" -> "6 (CAN 11 bits, 500 kbps)"
        "7" -> "7 (CAN 29 bits, 500 kbps)"
        "8" -> "8 (CAN 11 bits, 250 kbps)"
        "9" -> "9 (CAN 29 bits, 250 kbps)"
        "" -> "-"
        else -> p
    }

    private fun textoInfo(i: AdaptadorInfo): String {
        if (i.nome.isEmpty()) return ""
        return "Adaptador: ${i.nome}\n" +
            "Endereço: ${i.endereco}\n" +
            "Versão (ATI): ${i.versao.ifEmpty { "-" }}\n" +
            "Tensão (ATRV): ${i.tensao.ifEmpty { "-" }}\n" +
            "Protocolo (ATDPN): ${nomeProtocolo(i.protocolo)}"
    }

    private fun textoPids(s: Set<Int>): String {
        if (s.isEmpty()) return "(conecte para descobrir)"
        val sb = StringBuilder()
        for (d in PidDefinitions.todos) {
            sb.appendLine("${if (d.id in s) "✓" else "✗"} ${d.hex} ${d.nome}")
        }
        sb.append("Total declarado pela ECU: ${s.size} PIDs")
        return sb.toString()
    }

    private fun atualizarConsole() {
        if (consolePausado) return
        if (b.painelDebug.visibility != View.VISIBLE) return
        b.tvConsole.text = DebugLog.ultimas(400).joinToString("\n")
        b.tvContadores.text = Stats.resumo()
        b.svConsole.post { b.svConsole.fullScroll(View.FOCUS_DOWN) }
    }

    private fun tempo(seg: Double): String {
        val s = seg.toInt()
        return String.format(Locale.US, "%d:%02d:%02d", s / 3600, s % 3600 / 60, s % 60)
    }

    private fun atualizarGravacao() {
        val r = Session.resumoGravacao.value
        val ultima = Session.ultimaGravacao
        b.tvGravStatus.text = when {
            Session.gravando.value -> String.format(
                Locale.US, "GRAVANDO %s\n%d linhas, %d KB\n%.1f leituras/s, %d pedidos sem resposta",
                tempo(r.segundos), r.linhas, r.bytes / 1024, r.leiturasPorSeg, r.semResposta,
            )
            ultima != null -> "Última gravação: ${ultima.name}"
            else -> "Sem gravação. Conecte e toque em Iniciar."
        }
        val agora = SystemClock.elapsedRealtime()
        val vals = Session.valores.value
        val sb = StringBuilder()
        for (d in PidDefinitions.todos) {
            val l = vals[d.id] ?: continue
            val idade = (agora - l.quandoMs) / 1000
            val aviso = (if (l.suspeita) " suspeita" else "") + (if (idade > 5) " [${idade}s]" else "")
            sb.append(String.format(Locale.US, "%-20s %8.2f %s%s\n", d.nome.take(20), l.valor, d.unidade, aviso))
        }
        b.tvValores.text = sb.toString().trimEnd()
    }

    private fun copiarGravacao() {
        val dir = Session.ultimaGravacao
        if (dir == null || !dir.exists()) {
            toast("Ainda não há gravação.")
            return
        }
        if (Session.gravando.value) {
            toast("Pare a gravação antes de copiar.")
            return
        }
        if (checkSelfPermission(Manifest.permission.WRITE_EXTERNAL_STORAGE) != PackageManager.PERMISSION_GRANTED) {
            requestPermissions(arrayOf(Manifest.permission.WRITE_EXTERNAL_STORAGE), REQ_COPIA)
            return
        }
        val d = Exportador.copiarGravacao(this, dir)
        toast(if (d != null) "Copiado para Download/CRV-Logger/${d.name}" else "Não foi possível copiar.")
    }

    private fun exportar() {
        if (checkSelfPermission(Manifest.permission.WRITE_EXTERNAL_STORAGE) != PackageManager.PERMISSION_GRANTED) {
            requestPermissions(arrayOf(Manifest.permission.WRITE_EXTERNAL_STORAGE), REQ_STORAGE)
            return
        }
        val arq = Exportador.exportar(this)
        toast(if (arq != null) "Salvo em Download/CRV-Logger/${arq.name}" else "Não foi possível salvar o log.")
    }

    override fun onRequestPermissionsResult(requestCode: Int, permissions: Array<out String>, grantResults: IntArray) {
        super.onRequestPermissionsResult(requestCode, permissions, grantResults)
        if (requestCode == REQ_GPS_INICIAL) return
        if (requestCode == REQ_GPS) {
            if (grantResults.isEmpty() || grantResults[0] != PackageManager.PERMISSION_GRANTED) {
                toast("Sem permissão de localização: gravando sem GPS.")
            }
            Session.iniciarGravacao()
            return
        }
        if (requestCode == REQ_STORAGE || requestCode == REQ_COPIA) {
            if (grantResults.isNotEmpty() && grantResults[0] == PackageManager.PERMISSION_GRANTED) {
                if (requestCode == REQ_STORAGE) exportar() else copiarGravacao()
            } else {
                toast("Sem permissão de armazenamento, o log não pode ser salvo.")
            }
        }
    }

    private fun toast(msg: String) {
        Toast.makeText(this, msg, Toast.LENGTH_LONG).show()
    }

    companion object {
        private const val REQ_STORAGE = 10
        private const val REQ_COPIA = 11
        private const val REQ_GPS = 12
        private const val REQ_GPS_INICIAL = 13
    }
}
