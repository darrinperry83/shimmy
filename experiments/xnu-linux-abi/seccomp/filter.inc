/* Classic BPF instructions and the Linux arm64 seccomp_data wire layout. */
enum {
    RD_SC_KILL_THREAD = 0x00000000,
    RD_SC_KILL_PROCESS = 0x80000000,
    RD_SC_ERRNO = 0x00050000,
    RD_SC_LOG = 0x7ffc0000,
    RD_SC_ALLOW = 0x7fff0000,
    RD_SC_ACTION = 0xffff0000,
    RD_SC_MAX_INSNS = 4096,
    RD_SC_PATH_INSNS = 32768,
    RD_SC_MEMWORDS = 16,
    RD_SC_ARCH_AARCH64 = 0xc00000b7,
};

struct rd_sc_instruction {
    uint16_t code;
    uint8_t yes, no;
    uint32_t operand;
};

struct rd_sc_data {
    int32_t nr;
    uint32_t arch;
    uint64_t pc;
    uint64_t args[6];
};

_Static_assert(sizeof(struct rd_sc_instruction) == 8, "Linux sock_filter");
_Static_assert(sizeof(struct rd_sc_data) == 64, "Linux seccomp_data");

static bool
rd_sc_action_supported(uint32_t action)
{
    switch (action) {
    case RD_SC_KILL_THREAD:
    case RD_SC_KILL_PROCESS:
    case RD_SC_ERRNO:
    case RD_SC_LOG:
    case RD_SC_ALLOW:
        return true;
    default:
        return false;
    }
}

/* Slots initialized along every incoming path are valid scratch reads.
 * Classic-BPF jumps are forward, so one pass handles all predecessors. */
static int
rd_sc_validate(const struct rd_sc_instruction *instructions, uint32_t count, uint32_t *initialized)
{
    if (!count || instructions[count - 1].code != 0x06) return EINVAL;
    for (uint32_t i = 0; i < count; i++) initialized[i] = UINT32_MAX;
    initialized[0] = 0;
    for (uint32_t i = 0; i < count; i++) {
        const struct rd_sc_instruction instruction = instructions[i];
        uint32_t k = instruction.operand;
        uint32_t scratch = initialized[i];
        uint32_t target = i + 1;
        bool conditional = false;
        switch (instruction.code) {
        case 0x20: /* LD W ABS */
            if ((k & 3) || k > sizeof(struct rd_sc_data) - sizeof(uint32_t)) return EINVAL;
            break;
        case 0x00: case 0x01: /* LD/LDX IMM */
        case 0x80: case 0x81: /* LD/LDX LEN */
        case 0x07: case 0x87: /* TAX/TXA */
        case 0x04: case 0x0c: case 0x14: case 0x1c: /* ADD/SUB */
        case 0x24: case 0x2c: /* MUL */
        case 0x44: case 0x4c: case 0x54: case 0x5c: /* OR/AND */
        case 0xa4: case 0xac: case 0x84: /* XOR/NEG */
        case 0x3c: case 0x9c: /* DIV/MOD X */
        case 0x6c: case 0x7c: /* LSH/RSH X */
            break;
        case 0x34: case 0x94: /* DIV/MOD K */
            if (!k) return EINVAL;
            break;
        case 0x64: case 0x74: /* LSH/RSH K */
            if (k >= 32) return EINVAL;
            break;
        case 0x60: case 0x61: /* LD/LDX MEM */
            if (k >= RD_SC_MEMWORDS || !(scratch & (1U << k))) return EINVAL;
            break;
        case 0x02: case 0x03: /* ST/STX */
            if (k >= RD_SC_MEMWORDS) return EINVAL;
            if (scratch != UINT32_MAX) scratch |= 1U << k;
            break;
        case 0x05: /* JA */
            if (k >= count - target) return EINVAL;
            target += k;
            break;
        case 0x15: case 0x1d: case 0x25: case 0x2d:
        case 0x35: case 0x3d: case 0x45: case 0x4d:
            if (instruction.yes >= count - target || instruction.no >= count - target) return EINVAL;
            conditional = true;
            break;
        case 0x06: /* RET K */
            if (!rd_sc_action_supported(k & RD_SC_ACTION)) return ENOTSUP;
            continue;
        default:
            return EINVAL;
        }
        if (conditional) {
            initialized[target + instruction.yes] &= scratch;
            initialized[target + instruction.no] &= scratch;
        } else {
            initialized[target] &= scratch;
        }
    }
    return 0;
}

static uint32_t
rd_sc_evaluate(const struct rd_sc_instruction *instructions, const struct rd_sc_data *data)
{
    uint32_t a = 0, x = 0, memory[RD_SC_MEMWORDS] = {};
    for (uint32_t pc = 0;; pc++) {
        const struct rd_sc_instruction insn = instructions[pc];
        uint32_t k = insn.operand;
        uint32_t rhs = (insn.code & 8) ? x : k;
        switch (insn.code) {
        case 0x20: memcpy(&a, (const uint8_t *)data + k, sizeof(a)); break;
        case 0x00: a = k; break;
        case 0x01: x = k; break;
        case 0x80: a = sizeof(*data); break;
        case 0x81: x = sizeof(*data); break;
        case 0x07: x = a; break;
        case 0x87: a = x; break;
        case 0x60: a = memory[k]; break;
        case 0x61: x = memory[k]; break;
        case 0x02: memory[k] = a; break;
        case 0x03: memory[k] = x; break;
        case 0x04: case 0x0c: a += rhs; break;
        case 0x14: case 0x1c: a -= rhs; break;
        case 0x24: case 0x2c: a *= rhs; break;
        case 0x34: case 0x3c: if (!rhs) return 0; a /= rhs; break;
        case 0x94: case 0x9c: if (!rhs) return 0; a %= rhs; break;
        case 0x44: case 0x4c: a |= rhs; break;
        case 0x54: case 0x5c: a &= rhs; break;
        case 0xa4: case 0xac: a ^= rhs; break;
        case 0x64: case 0x6c: a <<= rhs & 31; break;
        case 0x74: case 0x7c: a >>= rhs & 31; break;
        case 0x84: a = 0U - a; break;
        case 0x05: pc += k; break;
        case 0x15: case 0x1d: pc += (a == rhs) ? insn.yes : insn.no; break;
        case 0x25: case 0x2d: pc += (a > rhs) ? insn.yes : insn.no; break;
        case 0x35: case 0x3d: pc += (a >= rhs) ? insn.yes : insn.no; break;
        case 0x45: case 0x4d: pc += (a & rhs) ? insn.yes : insn.no; break;
        case 0x06: return k;
        default: return RD_SC_KILL_PROCESS;
        }
    }
}
