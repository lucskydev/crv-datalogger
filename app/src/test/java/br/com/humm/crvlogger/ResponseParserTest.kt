package br.com.humm.crvlogger

import br.com.humm.crvlogger.elm.ElmError
import br.com.humm.crvlogger.elm.ResponseParser
import br.com.humm.crvlogger.elm.classificarLinha
import br.com.humm.crvlogger.pid.PidDefinitions
import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class ResponseParserTest {

    @Test
    fun respostaSimples() {
        val d = ResponseParser.mode01(listOf("410C1AF8"), 0x0C)
        assertArrayEquals(byteArrayOf(0x1A, 0xF8.toByte()), d)
    }

    @Test
    fun respostaComEspacos() {
        val d = ResponseParser.mode01(listOf("41 05 7B"), 0x05)
        assertArrayEquals(byteArrayOf(0x7B), d)
    }

    @Test
    fun pidDiferenteDevolveNull() {
        assertNull(ResponseParser.mode01(listOf("410D3C"), 0x0C))
    }

    @Test
    fun lixoDevolveNull() {
        assertNull(ResponseParser.mode01(listOf("41 0C 1"), 0x0C))
        assertNull(ResponseParser.mode01(listOf("ABC"), 0x0C))
    }

    @Test
    fun mapaDeSuportados() {
        val s = ResponseParser.suportados(0x00, byteArrayOf(0xBE.toByte(), 0x3F, 0xA8.toByte(), 0x13))
        assertEquals(18, s.size)
        assertTrue(0x0C in s)
        assertTrue(0x20 in s)
        assertFalse(0x02 in s)
    }

    @Test
    fun respostaMultiQuadro() {
        val linhas = listOf("008", "0: 41 0C 1A F8 0D 32", "1: 05 7B")
        val m = ResponseParser.mode01Multi(linhas) { PidDefinitions.bytesDe(it) }
        assertEquals(3, m.size)
        assertArrayEquals(byteArrayOf(0x1A, 0xF8.toByte()), m[0x0C])
        assertArrayEquals(byteArrayOf(0x32), m[0x0D])
        assertArrayEquals(byteArrayOf(0x7B), m[0x05])
    }

    @Test
    fun respostaMultiQuadroIncompletaEhRejeitada() {
        val linhas = listOf("00F", "0: 41 0C 0A 50 0D 00", "2: 36 B0 55 55 55 55 55")
        val m = ResponseParser.mode01Multi(linhas) { PidDefinitions.bytesDe(it) }
        assertTrue(m.isEmpty())
    }

    @Test
    fun errosDoElm() {
        assertEquals(ElmError.NO_DATA, classificarLinha("NO DATA"))
        assertEquals(ElmError.UNABLE_TO_CONNECT, classificarLinha("UNABLE TO CONNECT"))
        assertEquals(ElmError.BUS_ERROR, classificarLinha("BUS INIT: ...ERROR"))
        assertEquals(ElmError.BUS_ERROR, classificarLinha("CAN ERROR"))
        assertEquals(ElmError.DATA_ERROR, classificarLinha("BUFFER FULL"))
        assertEquals(ElmError.DATA_ERROR, classificarLinha("<DATA ERROR"))
        assertEquals(ElmError.UNKNOWN_CMD, classificarLinha("?"))
        assertEquals(ElmError.STOPPED, classificarLinha("STOPPED"))
        assertNull(classificarLinha("OK"))
        assertNull(classificarLinha("410C1AF8"))
        assertNull(classificarLinha("BUS INIT: OK"))
    }
}
