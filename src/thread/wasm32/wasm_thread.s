	# The process's instance has one __stack_pointer for all its threads:
	# these set it (and the thread pointer) for code about to run on a given
	# thread. Exported for the host (host/lkl_host.c).

	.globaltype __stack_pointer, i32
	.functype __wasm_clone_main (i32) -> ()
	.functype __set_thread_area (i32) -> (i32)

	# a CLONE_VM child's start: its start block (see clone.c) is at the top
	# of its stack
	.globl __wasm_clone_start
	.type __wasm_clone_start,@function
	.export_name __wasm_clone_start, __wasm_clone_start
__wasm_clone_start:
	.functype __wasm_clone_start (i32) -> ()
	local.get 0
	global.set __stack_pointer
	local.get 0
	call __wasm_clone_main
	end_function

	# a signal handler fn(sig), on stack sp with thread pointer tp
	.globl __wasm_sigcall1
	.type __wasm_sigcall1,@function
	.export_name __wasm_sigcall1, __wasm_sigcall1
__wasm_sigcall1:
	.functype __wasm_sigcall1 (i32, i32, i32, i32) -> ()
	local.get 2
	global.set __stack_pointer
	local.get 3
	call __set_thread_area
	drop
	local.get 1
	local.get 0
	call_indirect __indirect_function_table, (i32) -> ()
	end_function

	# an SA_SIGINFO handler fn(sig, info, uc), on stack sp with thread pointer tp
	.globl __wasm_sigcall3
	.type __wasm_sigcall3,@function
	.export_name __wasm_sigcall3, __wasm_sigcall3
__wasm_sigcall3:
	.functype __wasm_sigcall3 (i32, i32, i32, i32, i32, i32) -> ()
	local.get 4
	global.set __stack_pointer
	local.get 5
	call __set_thread_area
	drop
	local.get 1
	local.get 2
	local.get 3
	local.get 0
	call_indirect __indirect_function_table, (i32, i32, i32) -> ()
	end_function

	# for the syscall stub (wasm_syscall.c)
	.globl __wasm_get_sp
	.hidden __wasm_get_sp
	.type __wasm_get_sp,@function
__wasm_get_sp:
	.functype __wasm_get_sp () -> (i32)
	global.get __stack_pointer
	end_function

	.globl __wasm_set_sp
	.hidden __wasm_set_sp
	.type __wasm_set_sp,@function
__wasm_set_sp:
	.functype __wasm_set_sp (i32) -> ()
	local.get 0
	global.set __stack_pointer
	end_function

	.tabletype __indirect_function_table, funcref

	# cancellation points' "program counters", for pthread_cancel.c's
	# cancel_handler: __wasm_syscall_cp reports __cp_begin, which lies in
	# [__cp_begin, __cp_end) (so in one section, in this order)
	.section .rodata.__cp,"",@
	.globl __cp_begin
	.hidden __cp_begin
	.type __cp_begin,@object
__cp_begin:
	.int8 0
	.size __cp_begin, 1
	.globl __cp_end
	.hidden __cp_end
	.type __cp_end,@object
__cp_end:
	.int8 0
	.size __cp_end, 1
	.globl __cp_cancel
	.hidden __cp_cancel
	.type __cp_cancel,@object
__cp_cancel:
	.int8 0
	.size __cp_cancel, 1
