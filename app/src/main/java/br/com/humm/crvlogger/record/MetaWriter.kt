package br.com.humm.crvlogger.record

import br.com.humm.crvlogger.AdaptadorInfo
import br.com.humm.crvlogger.pid.PidDef
import br.com.humm.crvlogger.pid.hex2
import org.json.JSONArray
import org.json.JSONObject
import java.io.File
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale

/** Grava `<base>_meta.json` com o resumo da gravação. */
object MetaWriter {
    fun gravar(
        dir: File,
        base: String,
        versaoApp: String,
        inicioReal: Long,
        fimReal: Long,
        info: AdaptadorInfo,
        declarados: Set<Int>,
        pids: List<PidDef>,
        resumo: List<ResumoPid>,
        linhas: Int,
        testeVelocidade: String,
    ) {
        val fmt = SimpleDateFormat("yyyy-MM-dd'T'HH:mm:ss", Locale.US)
        val o = JSONObject()
        o.put("app", versaoApp)
        o.put("inicio", fmt.format(Date(inicioReal)))
        o.put("fim", fmt.format(Date(fimReal)))
        o.put("duracao_s", (fimReal - inicioReal) / 1000)
        o.put("linhas", linhas)
        val ad = JSONObject()
        ad.put("nome", info.nome)
        ad.put("endereco", info.endereco)
        ad.put("versao_ati", info.versao)
        ad.put("tensao_atrv", info.tensao)
        ad.put("protocolo_atdpn", info.protocolo)
        o.put("adaptador", ad)
        o.put("pids_declarados", JSONArray(declarados.sorted().map { hex2(it) }))
        o.put("pids_na_fila", JSONArray(pids.map { it.hex }))
        val arr = JSONArray()
        for (r in resumo) {
            val j = JSONObject()
            j.put("pid", r.pid.hex)
            j.put("nome", r.pid.nome)
            j.put("unidade", r.pid.unidade)
            j.put("so_motor", r.pid.soMotor)
            j.put("leituras", r.n)
            j.put("suspeitas", r.suspeitas)
            if (r.n > 0 && r.min <= r.max) {
                j.put("min", r.min)
                j.put("media", r.soma / r.n)
                j.put("max", r.max)
            } else {
                j.put("min", JSONObject.NULL)
                j.put("media", JSONObject.NULL)
                j.put("max", JSONObject.NULL)
            }
            arr.put(j)
        }
        o.put("resumo_por_pid", arr)
        o.put("teste_velocidade", testeVelocidade)
        File(dir, "${base}_meta.json").writeText(o.toString(2), Charsets.UTF_8)
    }
}
