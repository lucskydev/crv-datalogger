package br.com.humm.crvlogger.pid

/** Grupos de leitura e a taxa-alvo inicial de cada um (seção 6 do projeto). */
enum class Grupo(val taxaHz: Double) {
    RAPIDO(3.0),
    MEDIO(1.0),
    LENTO(0.4),
}

fun hex2(v: Int): String = "%02X".format(v)

/**
 * Definição de um PID do modo 01. [decodificar] recebe os bytes A, B, C... como inteiros 0..255.
 * [soMotor]: no CR-V só a ECU 11 (motor) responde esse PID, e ela atende só parte dos pedidos.
 * [faixa]: valores fora dela são gravados com a flag "suspeita".
 */
class PidDef(
    val id: Int,
    val nome: String,
    val unidade: String,
    val bytes: Int,
    val grupo: Grupo,
    val padrao: Boolean,
    val soMotor: Boolean = false,
    val faixa: ClosedFloatingPointRange<Double>? = null,
    val decodificar: (IntArray) -> Double,
) {
    val hex: String get() = hex2(id)

    /** [dados] são os bytes depois do cabeçalho `41 XX`. Devolve null se vierem bytes de menos. */
    fun decodeBytes(dados: ByteArray): Double? {
        if (dados.size < bytes) return null
        val a = IntArray(bytes) { dados[it].toInt() and 0xFF }
        return decodificar(a)
    }
}

object PidDefinitions {

    val todos: List<PidDef> = listOf(
        PidDef(0x0C, "Rotação do motor", "rpm", 2, Grupo.RAPIDO, true, faixa = 0.0..8000.0) { (256.0 * it[0] + it[1]) / 4.0 },
        PidDef(0x0D, "Velocidade", "km/h", 1, Grupo.RAPIDO, true, faixa = 0.0..250.0) { it[0].toDouble() },
        PidDef(0x10, "Vazão de ar (MAF)", "g/s", 2, Grupo.MEDIO, true, soMotor = true, faixa = 0.0..300.0) { (256.0 * it[0] + it[1]) / 100.0 },
        PidDef(0x06, "STFT banco 1", "%", 1, Grupo.MEDIO, true, soMotor = true, faixa = -50.0..50.0) { it[0] * 100.0 / 128.0 - 100.0 },
        PidDef(0x07, "LTFT banco 1", "%", 1, Grupo.MEDIO, true, soMotor = true, faixa = -50.0..50.0) { it[0] * 100.0 / 128.0 - 100.0 },
        // Sensor A/F de banda larga: 4 bytes (A,B = lambda; C,D = tensão). Só A e B são usados aqui.
        PidDef(0x34, "Sensor A/F (lambda)", "λ", 4, Grupo.MEDIO, true, soMotor = true, faixa = 0.5..2.0) { 2.0 * (256.0 * it[0] + it[1]) / 65536.0 },
        PidDef(0x24, "Sensor A/F (lambda)", "λ", 4, Grupo.MEDIO, true, soMotor = true, faixa = 0.5..2.0) { 2.0 * (256.0 * it[0] + it[1]) / 65536.0 },
        PidDef(0x0B, "Pressão do coletor (MAP)", "kPa", 1, Grupo.MEDIO, true, faixa = 5.0..255.0) { it[0].toDouble() },
        PidDef(0x04, "Carga calculada do motor", "%", 1, Grupo.MEDIO, true, faixa = 0.0..100.0) { it[0] * 100.0 / 255.0 },
        PidDef(0x05, "Temp. líquido de arrefecimento", "°C", 1, Grupo.LENTO, true, faixa = -30.0..130.0) { it[0] - 40.0 },
        PidDef(0x42, "Tensão do módulo (ECU)", "V", 2, Grupo.LENTO, true, faixa = 6.0..18.0) { (256.0 * it[0] + it[1]) / 1000.0 },
        PidDef(0x1F, "Tempo desde a partida", "s", 2, Grupo.LENTO, true, soMotor = true) { 256.0 * it[0] + it[1] },
        PidDef(0x33, "Pressão barométrica", "kPa", 1, Grupo.LENTO, true, faixa = 50.0..110.0) { it[0].toDouble() },
        PidDef(0x0F, "Temp. ar de admissão", "°C", 1, Grupo.LENTO, true, faixa = -30.0..100.0) { it[0] - 40.0 },
        // Opcionais (desligados por padrão)
        PidDef(0x0E, "Avanço da ignição", "°", 1, Grupo.MEDIO, false, soMotor = true, faixa = -30.0..60.0) { it[0] / 2.0 - 64.0 },
        PidDef(0x11, "Posição da borboleta", "%", 1, Grupo.MEDIO, false, faixa = 0.0..100.0) { it[0] * 100.0 / 255.0 },
        PidDef(0x49, "Posição do pedal (D)", "%", 1, Grupo.MEDIO, false, faixa = 0.0..100.0) { it[0] * 100.0 / 255.0 },
        PidDef(0x3C, "Temp. catalisador B1S1", "°C", 2, Grupo.LENTO, false, soMotor = true, faixa = -40.0..1000.0) { (256.0 * it[0] + it[1]) / 10.0 - 40.0 },
    )

    /** MAP e carga: os primeiros a sair se o adaptador for lento (seção 4). */
    val RECUAVEIS: Set<Int> = setOf(0x0B, 0x04)

    private val mapa: Map<Int, PidDef> = todos.associateBy { it.id }

    fun porId(id: Int): PidDef? = mapa[id]

    fun bytesDe(id: Int): Int? = mapa[id]?.bytes

    /** PIDs padrão que a ECU declarou. Se ela declarar 0x34 e 0x24, fica só o 0x34. */
    fun selecionar(suportados: Set<Int>): List<PidDef> {
        val base = todos.filter { it.padrao && it.id in suportados }
        val tem34 = base.any { it.id == 0x34 }
        return base.filter { !(it.id == 0x24 && tem34) }
    }
}
