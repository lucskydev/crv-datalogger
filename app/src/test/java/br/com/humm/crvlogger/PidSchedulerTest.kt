package br.com.humm.crvlogger

import br.com.humm.crvlogger.pid.PidDef
import br.com.humm.crvlogger.pid.PidDefinitions
import br.com.humm.crvlogger.pid.PidScheduler
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test

class PidSchedulerTest {

    private fun pids(vararg ids: Int): List<PidDef> = ids.map { PidDefinitions.porId(it)!! }

    @Test
    fun pidDoMotorSempreSozinho() {
        val s = PidScheduler(pids(0x0C, 0x0D, 0x0B, 0x04, 0x10, 0x06, 0x34), 0)
        var agora = 0L
        var sozinhos = 0
        repeat(100) {
            agora += 150
            val p = s.proximoPedido(agora)
            assertTrue(p.size <= 3)
            assertTrue(1 + p.sumOf { 1 + it.bytes } <= 7)
            if (p.any { it.soMotor }) { assertEquals(1, p.size); sozinhos++ }
            p.forEach { s.ok(it.id, agora) }
        }
        assertTrue(sozinhos in 5..15)
    }

    @Test
    fun maisAtrasadoVemPrimeiro() {
        val s = PidScheduler(pids(0x0C, 0x05, 0x0B, 0x04), 0)
        // 0x0C (3 Hz) tem o prazo mais curto: depois de 1 s é o mais atrasado.
        assertEquals(0x0C, s.proximoPedido(1000).first().id)
    }

    @Test
    fun pidSemRespostaFicaPausadoDepoisDeVariasFalhas() {
        val s = PidScheduler(pids(0x0C, 0x34), 0)
        var pausou = false
        repeat(PidScheduler.LIMITE_FALHAS) { pausou = s.falhou(0x34, 1000L + it) }
        assertTrue(pausou)
        assertTrue(s.proximoPedido(2000).none { it.id == 0x34 })
        assertTrue(s.proximoPedido(100_000).any { it.id == 0x34 })
    }

    @Test
    fun selecionaSoOQueAEcuDeclarou() {
        val sel = PidDefinitions.selecionar(setOf(0x0C, 0x0D, 0x34, 0x24, 0x12))
        assertEquals(listOf(0x0C, 0x0D, 0x34), sel.map { it.id })
    }
}
