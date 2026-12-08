#include <base/common.hpp>
#include <emu/frontend_emu.hpp>
#include <hardware/sync.h>
#include <cstring>
#include <iterator>

namespace mite {

// Each group of mapper code in flash, and the slot it runs from (mite_cold_text.incl)
extern "C" const byte __load_start_mapper_other[], __load_stop_mapper_other[];
extern "C" const byte __load_start_mapper_mmc3[], __load_stop_mapper_mmc3[];
extern "C" const byte __load_start_mapper_mmc5[], __load_stop_mapper_mmc5[];
extern "C" const byte __load_start_mapper_vrc[], __load_stop_mapper_vrc[];
extern "C" const byte __load_start_mapper_bank_select[], __load_stop_mapper_bank_select[];
extern "C" const byte __load_start_mapper_jy[], __load_stop_mapper_jy[];
extern "C" const byte __load_start_mapper_latch[], __load_stop_mapper_latch[];
extern "C" const byte __load_start_mapper_bank_regs[], __load_stop_mapper_bank_regs[];
extern "C" const byte __load_start_mapper_rambo[], __load_stop_mapper_rambo[];
extern "C" const byte __load_start_mapper_namco[], __load_stop_mapper_namco[];
extern "C" const byte __load_start_mapper_cycle_irq[], __load_stop_mapper_cycle_irq[];
extern "C" const byte __load_start_mapper_sachen[], __load_stop_mapper_sachen[];
extern "C" const byte __load_start_mapper_vrc7[], __load_stop_mapper_vrc7[];
extern "C" const byte __load_start_mapper_fk23[], __load_stop_mapper_fk23[];
extern "C" const byte __load_start_mapper_fds[], __load_stop_mapper_fds[];
extern "C" const byte __load_start_mapper_mmc3_outer[], __load_stop_mapper_mmc3_outer[];
extern "C" const byte __load_start_mapper_mmc1[], __load_stop_mapper_mmc1[];
extern "C" byte __mapper_slot[];

MITE_COLD void frontend_load_mapper_code(MapperFamily family)
{
    static constexpr const byte* GROUPS[][2] MITE_COLD_RODATA = {
        {__load_start_mapper_other, __load_stop_mapper_other},
        {__load_start_mapper_mmc3, __load_stop_mapper_mmc3},
        {__load_start_mapper_mmc5, __load_stop_mapper_mmc5},
        {__load_start_mapper_vrc, __load_stop_mapper_vrc},
        {__load_start_mapper_bank_select, __load_stop_mapper_bank_select},
        {__load_start_mapper_jy, __load_stop_mapper_jy},
        {__load_start_mapper_latch, __load_stop_mapper_latch},
        {__load_start_mapper_bank_regs, __load_stop_mapper_bank_regs},
        {__load_start_mapper_rambo, __load_stop_mapper_rambo},
        {__load_start_mapper_namco, __load_stop_mapper_namco},
        {__load_start_mapper_cycle_irq, __load_stop_mapper_cycle_irq},
        {__load_start_mapper_sachen, __load_stop_mapper_sachen},
        {__load_start_mapper_vrc7, __load_stop_mapper_vrc7},
        {__load_start_mapper_fk23, __load_stop_mapper_fk23},
        {__load_start_mapper_fds, __load_stop_mapper_fds},
        {__load_start_mapper_mmc3_outer, __load_stop_mapper_mmc3_outer},
        {__load_start_mapper_mmc1, __load_stop_mapper_mmc1},
    };
    static_assert(std::size(GROUPS) == MAPPER_FAMILY_COUNT);
    auto [start, stop] = GROUPS[family];
    memcpy(__mapper_slot, start, stop - start);
    __dsb();
    __isb();
}

} // namespace mite
