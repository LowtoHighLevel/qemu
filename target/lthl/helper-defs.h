DEF_HELPER_1(lthl_illegal_instruction, noreturn, env);
DEF_HELPER_1(lthl_require_supervisor, void, env);
DEF_HELPER_2(lthl_check_enteru_target, void, env, i32);
DEF_HELPER_3(lthl_int, void, env, i32, i32);
DEF_HELPER_1(lthl_iret, void, env);
DEF_HELPER_2(lthl_write_epc, void, env, i32);
DEF_HELPER_3(lthl_mmu_write, void, env, i32, i32);
DEF_HELPER_1(lthl_tlbflush, void, env);

