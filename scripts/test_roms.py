#!/usr/bin/env python3
"""Runs the test ROMs of ../roms/nes_test_roms/ (see docs/llm/testing.md), and prints the failures and
a summary. A build given by its name is brought up to date first.

Each ROM runs with its own header (not the DB's), for at most its frames, and passes by the $6000
protocol or else by its --pass text. Options after -- go to mite_headless for every ROM, e.g.
-- --show-every 0 to run the tests on hidden frames, or -- --round-trip to save, reset and reload the
state after every frame.
"""

import argparse
import shlex
import subprocess
import sys

from lib import headless, paths
from lib.common import fail
from lib.paths import TEST_ROMS

BLARGG_2005 = "--frames 300 --pass '$01' " + " ".join(f"--fail '${code:02}'" for code in range(2, 9))
PASSED_FAILED = "--frames 300 --pass PASSED --fail FAILED"
TEST_APU_2 = "--frames 120 --pass 'TEST PASSED' --fail 'TEST FAILED'"
READ4 = "--frames 300 --fail Failed --fail Error"

# A ROM per line, its path under TEST_ROMS, then its mite_headless options
AREAS = {
    "cpu_ppu": f"""
instr_test-v5/all_instrs.nes --frames 3000
blargg_nes_cpu_test5/cpu.nes --frames 1500 --pass 'All tests complete' --fail Failed --fail Error
instr_test-v5/rom_singles/07-abs_xy.nes --frames 3000
cpu_timing_test6/cpu_timing_test.nes --frames 1100 --pass PASSED --fail FAILED
instr_timing/instr_timing.nes --frames 3000
cpu_dummy_reads/cpu_dummy_reads.nes --frames 300 --pass Passed --fail Failed
cpu_dummy_writes/cpu_dummy_writes_oam.nes
cpu_dummy_writes/cpu_dummy_writes_ppumem.nes
cpu_reset/registers.nes
cpu_reset/ram_after_reset.nes
oam_read/oam_read.nes
oam_stress/oam_stress.nes --frames 3000
ppu_vbl_nmi/ppu_vbl_nmi.nes --frames 3000
vbl_nmi_timing/1.frame_basics.nes {PASSED_FAILED}
vbl_nmi_timing/2.vbl_timing.nes {PASSED_FAILED}
vbl_nmi_timing/3.even_odd_frames.nes {PASSED_FAILED}
vbl_nmi_timing/4.vbl_clear_timing.nes {PASSED_FAILED}
vbl_nmi_timing/5.nmi_suppression.nes {PASSED_FAILED}
vbl_nmi_timing/6.nmi_disable.nes {PASSED_FAILED}
vbl_nmi_timing/7.nmi_timing.nes {PASSED_FAILED}
blargg_ppu_tests_2005.09.15b/palette_ram.nes {BLARGG_2005}
blargg_ppu_tests_2005.09.15b/sprite_ram.nes {BLARGG_2005}
blargg_ppu_tests_2005.09.15b/vram_access.nes {BLARGG_2005}
ppu_read_buffer/test_ppu_read_buffer.nes --frames 3000
sprite_hit_tests_2005.10.05/01.basics.nes {PASSED_FAILED}
sprite_hit_tests_2005.10.05/02.alignment.nes {PASSED_FAILED}
sprite_hit_tests_2005.10.05/03.corners.nes {PASSED_FAILED}
sprite_hit_tests_2005.10.05/04.flip.nes {PASSED_FAILED}
sprite_hit_tests_2005.10.05/05.left_clip.nes {PASSED_FAILED}
sprite_hit_tests_2005.10.05/06.right_edge.nes {PASSED_FAILED}
sprite_hit_tests_2005.10.05/07.screen_bottom.nes {PASSED_FAILED}
sprite_hit_tests_2005.10.05/08.double_height.nes {PASSED_FAILED}
sprite_hit_tests_2005.10.05/09.timing_basics.nes {PASSED_FAILED}
sprite_hit_tests_2005.10.05/10.timing_order.nes {PASSED_FAILED}
sprite_hit_tests_2005.10.05/11.edge_timing.nes {PASSED_FAILED}
sprite_overflow_tests/1.Basics.nes {PASSED_FAILED}
sprite_overflow_tests/2.Details.nes {PASSED_FAILED}
sprite_overflow_tests/3.Timing.nes {PASSED_FAILED}
sprite_overflow_tests/4.Obscure.nes {PASSED_FAILED}
sprite_overflow_tests/5.Emulator.nes {PASSED_FAILED}
""",
    # dma_2007_read and double_2007_read only print a CRC: the accepted values come from their sources
    "apu": f"""
apu_test/rom_singles/1-len_ctr.nes
apu_test/rom_singles/2-len_table.nes
apu_test/rom_singles/3-irq_flag.nes
apu_test/rom_singles/4-jitter.nes
apu_test/rom_singles/5-len_timing.nes
apu_test/rom_singles/6-irq_flag_timing.nes
apu_test/rom_singles/7-dmc_basics.nes
apu_test/rom_singles/8-dmc_rates.nes
apu_reset/4015_cleared.nes
apu_reset/4017_timing.nes
apu_reset/4017_written.nes
apu_reset/irq_flag_cleared.nes
apu_reset/len_ctrs_enabled.nes
apu_reset/works_immediately.nes
blargg_apu_2005.07.30/01.len_ctr.nes {BLARGG_2005}
blargg_apu_2005.07.30/02.len_table.nes {BLARGG_2005}
blargg_apu_2005.07.30/03.irq_flag.nes {BLARGG_2005}
blargg_apu_2005.07.30/04.clock_jitter.nes {BLARGG_2005}
blargg_apu_2005.07.30/05.len_timing_mode0.nes {BLARGG_2005}
blargg_apu_2005.07.30/06.len_timing_mode1.nes {BLARGG_2005}
blargg_apu_2005.07.30/07.irq_flag_timing.nes {BLARGG_2005}
blargg_apu_2005.07.30/08.irq_timing.nes {BLARGG_2005}
blargg_apu_2005.07.30/09.reset_timing.nes {BLARGG_2005}
blargg_apu_2005.07.30/10.len_halt_timing.nes {BLARGG_2005}
blargg_apu_2005.07.30/11.len_reload_timing.nes {BLARGG_2005}
test_apu_2/test_1.nes {TEST_APU_2}
test_apu_2/test_2.nes {TEST_APU_2}
test_apu_2/test_3.nes {TEST_APU_2}
test_apu_2/test_4.nes {TEST_APU_2}
test_apu_2/test_5.nes {TEST_APU_2}
test_apu_2/test_6.nes {TEST_APU_2}
test_apu_2/test_7.nes {TEST_APU_2}
test_apu_2/test_8.nes {TEST_APU_2}
test_apu_2/test_9.nes {TEST_APU_2}
test_apu_2/test_10.nes {TEST_APU_2}
test_apu_2/test_11.nes {TEST_APU_2}
dmc_dma_during_read4/dma_2007_read.nes {READ4} --pass 159A7A8F --pass 5E3DF9C4
dmc_dma_during_read4/dma_2007_write.nes {READ4} --pass Passed
dmc_dma_during_read4/dma_4016_read.nes {READ4} --pass Passed
dmc_dma_during_read4/double_2007_read.nes {READ4} --pass 85CFD627 --pass F018C287 --pass 440EF923 --pass E52F41A5
dmc_dma_during_read4/read_write_2007.nes {READ4} --pass Passed
sprdma_and_dmc_dma/sprdma_and_dmc_dma.nes --frames 1800
sprdma_and_dmc_dma/sprdma_and_dmc_dma_512.nes --frames 1800
cpu_interrupts_v2/rom_singles/1-cli_latency.nes
cpu_interrupts_v2/rom_singles/2-nmi_and_brk.nes
cpu_interrupts_v2/rom_singles/3-nmi_and_irq.nes
cpu_interrupts_v2/rom_singles/4-irq_and_dma.nes
cpu_interrupts_v2/rom_singles/5-branch_delays_irq.nes
""",
    # The tests for the older MMC3 revision and the MMC6 run with a NES 2.0 header for submappers 4 and 1
    "mappers": f"""
mmc3_test_2/rom_singles/1-clocking.nes
mmc3_test_2/rom_singles/2-details.nes
mmc3_test_2/rom_singles/3-A12_clocking.nes
mmc3_test_2/rom_singles/4-scanline_timing.nes
mmc3_test_2/rom_singles/5-MMC3.nes
mmc3_test_2/rom_singles/6-MMC3_alt_submapper4.nes
mmc3_test/6-MMC6_submapper1.nes
mmc3_irq_tests/1.Clocking.nes {PASSED_FAILED}
mmc3_irq_tests/2.Details.nes {PASSED_FAILED}
mmc3_irq_tests/3.A12_clocking.nes {PASSED_FAILED}
mmc3_irq_tests/4.Scanline_timing.nes {PASSED_FAILED}
mmc3_irq_tests/5.MMC3_rev_A_submapper4.nes {PASSED_FAILED}
mmc3_irq_tests/6.MMC3_rev_B.nes {PASSED_FAILED}
""",
}


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter,
                                     usage="%(prog)s [options] [-- MITE_HEADLESS_OPTION...]")
    parser.add_argument("-v", "--verbose", action="store_true",
                        help="also print the ROMs that passed, their whole output and the runner's info logs")
    parser.add_argument("--area", action="append", choices=AREAS, help="run only this area's ROMs (repeatable)")
    paths.add_build_options(parser, "test", default="release")
    own, extra = headless.split_options(sys.argv[1:])
    args = parser.parse_args(own)
    runner = headless.runner(args.build)
    if not TEST_ROMS.is_dir():
        fail(f"no {TEST_ROMS} (see docs/llm/testing.md)")
    tests = [shlex.split(line) for area in args.area or AREAS for line in AREAS[area].strip().splitlines()]

    def run(test):
        rom, *options = test
        return subprocess.run([runner, rom, "--no-nes20-db", *options, *extra], cwd=TEST_ROMS, stdin=subprocess.DEVNULL,
                              capture_output=True, text=True, errors="replace")

    passed = 0
    for (rom, *_), result in zip(tests, headless.parallel(run, tests)):
        logs = [line for line in result.stderr.splitlines() if args.verbose or not line.startswith("[I] ")]
        if logs:
            print("\n".join(logs), file=sys.stderr)
        output = result.stdout.splitlines() or [f"CRASH (exit {result.returncode})"]
        passed += result.returncode == 0
        if result.returncode != 0 or args.verbose:
            print(f"{rom:58} {output[0]}")
        if args.verbose and output[1:]:
            print("\n".join(output[1:]))
    print(f"{passed}/{len(tests)} ROMs passed")
    sys.exit(passed != len(tests))


if __name__ == "__main__":
    main()
