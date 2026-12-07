// Runs every test group. Exit code 0 = all passed (CTest uses this).
#include "check.h"

void run_cpu_tests();   // test_arm_cpu.cpp  (Step 1)
void run_exec_tests();    // test_arm_exec.cpp   (Step 2a)
void run_memory_tests();  // test_arm_memory.cpp (Step 2b)
void run_thumb_tests();   // test_thumb.cpp      (Step 2c)
void run_nds_tests();     // test_nds.cpp        (Step 3a)

int main() {
    run_cpu_tests();
    run_exec_tests();
    run_memory_tests();
    run_thumb_tests();
    run_nds_tests();
    if (failures == 0) std::printf("\nAll %d checks passed.\n", checks);
    else std::printf("\n%d of %d checks FAILED.\n", failures, checks);
    return failures == 0 ? 0 : 1;
}
