package br.com.humm.crvlogger

import br.com.humm.crvlogger.pid.PidDefinitions
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Test

class PidDecoderTest {

    private fun dec(pid: Int, vararg bytes: Int): Double? =
        PidDefinitions.porId(pid)!!.decodeBytes(ByteArray(bytes.size) { bytes[it].toByte() })

    @Test
    fun rpm() = assertEquals(1726.0, dec(0x0C, 0x1A, 0xF8)!!, 1e-9)

    @Test
    fun temperatura() = assertEquals(83.0, dec(0x05, 0x7B)!!, 1e-9)

    @Test
    fun velocidade() = assertEquals(60.0, dec(0x0D, 60)!!, 1e-9)

    @Test
    fun maf() = assertEquals(12.34, dec(0x10, 0x04, 0xD2)!!, 1e-9)

    @Test
    fun fuelTrim() {
        assertEquals(0.0, dec(0x06, 0x80)!!, 1e-9)
        assertEquals(-100.0, dec(0x07, 0x00)!!, 1e-9)
    }

    @Test
    fun lambda() = assertEquals(1.0, dec(0x34, 0x80, 0x00, 0x00, 0x00)!!, 1e-9)

    @Test
    fun tensaoEcu() = assertEquals(14.122, dec(0x42, 0x37, 0x2A)!!, 1e-9)

    @Test
    fun bytesDeMenosDevolveNull() = assertNull(dec(0x0C, 0x1A))
}
