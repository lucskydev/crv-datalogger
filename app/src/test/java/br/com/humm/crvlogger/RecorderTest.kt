package br.com.humm.crvlogger

import br.com.humm.crvlogger.pid.PidDefinitions
import br.com.humm.crvlogger.record.Recorder
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder
import java.io.File

class RecorderTest {
    @get:Rule
    val tmp = TemporaryFolder()

    @Test
    fun escreveCabecalhoLinhasEFlag() {
        var t = 1000L
        val rec = Recorder(File(tmp.root, "g"), "g") { t }
        t = 1500L
        val normal = rec.leitura(PidDefinitions.porId(0x0C)!!, 803.5)
        t = 2250L
        val suspeita = rec.leitura(PidDefinitions.porId(0x05)!!, -36.0)
        rec.evento("ECU_SEM_RESPOSTA", "AUTO")
        rec.fechar()

        val csv = File(tmp.root, "g/g.csv").readLines(Charsets.UTF_8)
        assertEquals("SECONDS;PID;VALUE;UNITS;LATITUDE;LONGTITUDE;FLAG", csv[0])
        assertEquals("0.500;Rotação do motor;803.500;rpm;0;0;", csv[1])
        assertEquals("1.250;Temp. líquido de arrefecimento;-36.000;°C;0;0;suspeita", csv[2])
        assertFalse(normal)
        assertTrue(suspeita)
        assertEquals(2, rec.linhas)

        val ev = File(tmp.root, "g/g_eventos.csv").readLines(Charsets.UTF_8)
        assertEquals("SECONDS;TIPO;ORIGEM;TEXTO", ev[0])
        assertEquals("1.250;ECU_SEM_RESPOSTA;AUTO;", ev[1])
    }

    @Test
    fun comGpsGravaPosicaoEExtras() {
        val dir = java.nio.file.Files.createTempDirectory("rec").toFile()
        val r = Recorder(dir, "t") { 0L }
        r.fontePosicao = { doubleArrayOf(-23.5, -46.25) }
        r.extra("Velocidade GPS", "km/h", 50.0)
        r.fechar()
        val l = java.io.File(dir, "t.csv").readLines()
        assertEquals("0.000;Velocidade GPS;50.000;km/h;-23.500000;-46.250000;", l[1])
    }
}
