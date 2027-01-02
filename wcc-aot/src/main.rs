use codegen_core::*;
use njvm_ir::*;
use std::{
    env,
    ffi::OsString,
    fs,
    io::{self, Read, Write},
    path::{Path, PathBuf},
    process::{Command, ExitCode},
};
type Result<T> = std::result::Result<T, Box<dyn std::error::Error>>;

fn parse_level(digit: &str) -> Option<njvm::OptimizationLevel> {
    match digit {
        "0" => Some(njvm::OptimizationLevel::O0),
        "1" => Some(njvm::OptimizationLevel::O1),
        "2" => Some(njvm::OptimizationLevel::O2),
        "3" => Some(njvm::OptimizationLevel::O3),
        _ => None,
    }
}

fn level_from_env() -> njvm::OptimizationLevel {
    parse_level(env::var("NJVM_OPT_LEVEL").unwrap_or_default().trim())
        .unwrap_or(njvm::OptimizationLevel::O0)
}

fn prepare(m: &mut Module, emit_obj_only: bool) -> Result<(Vec<u8>, u64)> {
    let (g, extra) = match m.globals.as_slice() {
        [g] => (g, None),
        [g, base] => (g, Some(*base)),
        _ => return Err("expected wcc stack global".into()),
    };
    if extra.is_some_and(|b| b.ty.mutable) {
        return Err("unexpected mutable second global".into());
    }
    let InitExpr::Const(ConstVal::I64(size)) = g.init else {
        return Err("expected LP64 stack".into());
    };
    if !(0..=0x1000000).contains(&size) {
        return Err("invalid data size".into());
    }
    let bss_base = match extra.map(|b| b.init) {
        Some(InitExpr::Const(ConstVal::I64(b)))
            if (0..=size).contains(&b) && (b > 0 || m.data.is_empty()) =>
        {
            b as usize
        }
        _ => size as usize,
    };
    let bss_size = (size as usize - bss_base) as u64;
    let mut data = vec![0; bss_base];
    for d in m.data.drain(..) {
        let SegmentMode::Active {
            index: 0,
            offset: InitExpr::Const(ConstVal::I32(offset)),
        } = d.mode
        else {
            return Err("unsupported native segment".into());
        };
        let start = usize::try_from(offset)?;
        data.get_mut(start..start + d.bytes.len())
            .ok_or("data out of bounds")?
            .copy_from_slice(&d.bytes);
    }
    m.stack_pointer = None;
    m.globals.clear();
    let mut main_fn_idx = None;
    if !emit_obj_only {
        for e in &mut m.exports {
            if e.name == "main" {
                e.name = "aot_main".into();
                main_fn_idx = Some(e.index);
            }
        }
    }
    if let Some(aot_main_idx) = main_fn_idx {
        let user_params = m.functions[aot_main_idx as usize].params.clone();
        let user_results = m.functions[aot_main_idx as usize].results.clone();
        let call_args: Vec<Expr> = (0..user_params.len())
            .map(|i| Expr::LocalGet(i as u32))
            .collect();
        let ret_ty = user_results.first().copied();
        let mut body = Vec::new();
        let mut locals = Vec::new();
        if let Some(ty) = ret_ty {
            let ret_local = user_params.len() as u32;
            locals.push(ty);
            body.push(Op::LocalSet {
                idx: ret_local,
                val: Expr::Call {
                    func_idx: aot_main_idx,
                    args: call_args,
                },
            });
            body.push(Op::Return {
                vals: vec![Expr::LocalGet(ret_local)],
            });
        } else {
            body.push(Op::Call {
                func_idx: aot_main_idx,
                args: call_args,
            });
            body.push(Op::Return { vals: vec![] });
        }
        let wrapper_idx = m.functions.len() as u32;
        m.functions.push(Function {
            params: user_params,
            results: user_results,
            locals,
            body,
        });
        m.exports.push(Export {
            name: "main".into(),
            kind: ExportKind::Function,
            index: wrapper_idx,
        });
    }
    let has_aot_trap_export = emit_obj_only || m.exports.iter().any(|e| e.name == "aot_trap");
    if !has_aot_trap_export {
        let exit_sig = m.call_c_sigs.len() as u32;
        m.call_c_sigs.push(CallCSig {
            params: vec![AbiType::I32],
            ret: AbiType::Void,
            fixed_args: None,
        });
        let exit_extern = m.extern_funcs.len() as u32;
        m.extern_funcs.push(ExternFunc {
            name: "_Exit".into(),
            sig: exit_sig,
            noreturn: true,
        });
        let trap_func_idx = m.functions.len() as u32;
        m.functions.push(Function {
            params: vec![],
            results: vec![],
            locals: vec![],
            body: vec![
                Op::CallC {
                    func_idx: exit_extern,
                    sig_override: None,
                    args: vec![Expr::Const {
                        ty: Type::I32,
                        val: ConstVal::I32(125),
                    }],
                    sret_dst: None,
                    ret_local: None,
                },
                Op::Return { vals: vec![] },
            ],
        });
        m.exports.push(Export {
            name: "aot_trap".into(),
            kind: ExportKind::Function,
            index: trap_func_idx,
        });
    }
    for f in &mut m.functions {
        for op in &mut f.body {
            let (name, dest, src, len, ty) = match op {
                Op::MemoryCopy { dest, src, len } => ("memmove", dest, src, len, AbiType::Ptr),
                Op::MemoryFill { dest, val, len } => ("memset", dest, val, len, AbiType::I32),
                Op::CallC {
                    func_idx,
                    args,
                    sig_override,
                    ..
                } if m.extern_funcs[*func_idx as usize].name == "__wcc_add_i32x4" => {
                    let sig = sig_override.unwrap_or(m.extern_funcs[*func_idx as usize].sig);
                    let sig = &m.call_c_sigs[sig as usize];
                    if sig.ret != AbiType::Void || sig.params != [AbiType::Ptr; 3] {
                        return Err(
                            "expected void __wcc_add_i32x4(int *, const int *, const int *)".into(),
                        );
                    }
                    let [dst, a, b] = args.as_slice() else {
                        return Err("expected three pointers".into());
                    };
                    let load = |p: &Expr| {
                        Expr::Load {
                            ty: MemType::V128,
                            ptr: p.clone().boxed(),
                            offset: 0,
                            align: 0,
                        }
                        .boxed()
                    };
                    *op = Op::Store {
                        ty: MemType::V128,
                        ptr: dst.clone(),
                        val: Expr::SimdBinary {
                            op: SimdBinaryOp::Add(SimdLaneShape::I32x4),
                            lhs: load(a),
                            rhs: load(b),
                        },
                        offset: 0,
                        align: 0,
                    };
                    continue;
                }
                _ => continue,
            };
            let sig = m.call_c_sigs.len() as u32;
            m.call_c_sigs.push(CallCSig {
                params: vec![AbiType::Ptr, ty, AbiType::U64],
                ret: AbiType::Ptr,
                fixed_args: None,
            });
            let func_idx = m.extern_funcs.len() as u32;
            m.extern_funcs.push(ExternFunc {
                name: name.into(),
                sig,
                noreturn: false,
            });
            *op = Op::CallC {
                func_idx,
                sig_override: None,
                args: vec![
                    dest.clone(),
                    src.clone(),
                    Expr::Convert {
                        from: Type::I32,
                        to: Type::U64,
                        val: len.clone().boxed(),
                    },
                ],
                sret_dst: None,
                ret_local: None,
            };
        }
    }
    Ok((data, bss_size))
}

fn target_named(name: &str) -> Result<TargetKind> {
    Ok(match name {
        "LinuxX86_64" => TargetKind::LinuxX86_64,
        "LinuxArm64" => TargetKind::LinuxArm64,
        "DarwinX86_64" => TargetKind::DarwinX86_64,
        "DarwinArm64" => TargetKind::DarwinArm64,
        "IosArm64" => TargetKind::IosArm64,
        "WindowsX86_64" => TargetKind::WindowsX86_64,
        "WindowsArm64" => TargetKind::WindowsArm64,
        "Portable64" => TargetKind::Portable64,
        _ => return Err(format!("unknown target: {name}").into()),
    })
}

fn target_spec(kind: TargetKind) -> Result<TargetSpec> {
    match kind {
        TargetKind::LinuxX86_64 => Ok(TargetSpec::linux_x86_64_native()),
        TargetKind::LinuxArm64 => Ok(TargetSpec::linux_arm64_native()),
        TargetKind::DarwinX86_64 => Ok(TargetSpec::darwin_x86_64_aot()),
        TargetKind::DarwinArm64 => Ok(TargetSpec::darwin_arm64_aot()),
        TargetKind::IosArm64 => Ok(TargetSpec::ios_arm64_aot()),
        TargetKind::WindowsX86_64 => Ok(TargetSpec::windows_x86_64_aot()),
        TargetKind::WindowsArm64 => Ok(TargetSpec::windows_arm64_aot()),
        TargetKind::Portable64 => {
            #[cfg(all(target_os = "linux", target_arch = "x86_64"))]
            {
                Ok(TargetSpec::linux_x86_64_native())
            }
            #[cfg(all(target_os = "linux", target_arch = "aarch64"))]
            {
                Ok(TargetSpec::linux_arm64_native())
            }
            #[cfg(all(target_os = "macos", target_arch = "x86_64"))]
            {
                Ok(TargetSpec::darwin_x86_64_aot())
            }
            #[cfg(all(target_os = "macos", target_arch = "aarch64"))]
            {
                Ok(TargetSpec::darwin_arm64_aot())
            }
            #[cfg(all(target_os = "windows", target_arch = "x86_64"))]
            {
                Ok(TargetSpec::windows_x86_64_aot())
            }
            #[cfg(all(target_os = "windows", target_arch = "aarch64"))]
            {
                Ok(TargetSpec::windows_arm64_aot())
            }
        }
        TargetKind::Wasm32 | TargetKind::Gpu64 => {
            Err("wcc-aot requires a Native64 target layout".into())
        }
    }
}

const MACHO_DATA_SECTIONS: usize = 200;

fn bound_name(symbol: &DataSymbol) -> Option<&String> {
    let referenced_by_own_name = symbol.weak && !symbol.is_local;
    symbol
        .bind_name
        .as_ref()
        .filter(|_| !referenced_by_own_name)
}

fn bindings_within(data_symbols: &[DataSymbol], is_bss: bool) -> Vec<(String, u64)> {
    data_symbols
        .iter()
        .filter(|s| !s.is_tls && s.is_bss == is_bss)
        .filter_map(|s| Some((bound_name(s)?.clone(), s.offset)))
        .collect()
}

fn name_section_start(artifact: &mut CompiledArtifact, name: &str, section: SectionId) {
    let symbols = &artifact.object.symbols;
    if !symbols
        .iter()
        .any(|s| s.section == section && s.offset == 0)
    {
        artifact.define_data_symbol(name, section, 0, 0, SymbolLinkage::Local);
    }
}

const X87_ROUTINES: [(&str, &[u8]); 6] = [
    (
        "__wcc_x87_load",
        &[
            0xdb, 0x2f, 0xdd, 0x5c, 0x24, 0xf8, 0xf2, 0x0f, 0x10, 0x44, 0x24, 0xf8, 0xc3,
        ],
    ),
    (
        "__wcc_x87_store",
        &[
            0xf2, 0x0f, 0x11, 0x44, 0x24, 0xf8, 0xdd, 0x44, 0x24, 0xf8, 0xdb, 0x3f, 0xc3,
        ],
    ),
    (
        "__wcc_x87_push_double",
        &[
            0xf2, 0x0f, 0x11, 0x44, 0x24, 0xf8, 0xdd, 0x44, 0x24, 0xf8, 0xc3,
        ],
    ),
    (
        "__wcc_x87_pop_double",
        &[
            0xdd, 0x5c, 0x24, 0xf8, 0xf2, 0x0f, 0x10, 0x44, 0x24, 0xf8, 0xc3,
        ],
    ),
    ("__wcc_x87_push", &[0xdb, 0x2f, 0xc3]),
    ("__wcc_x87_pop", &[0xdb, 0x3f, 0xc3]),
];

fn attach_x87_routines(artifact: &mut CompiledArtifact) {
    for (name, code) in X87_ROUTINES {
        let is_called = artifact
            .extern_symbols()
            .iter()
            .any(|symbol| symbol.name == name);
        if is_called {
            artifact.attach_section(
                &format!(".text.{name}"),
                SectionKind::Text,
                16,
                code.to_vec(),
                0,
                &[(name, 0)],
            );
        }
    }
}

fn scan_expr_gpu_internal(expr: &Expr, imp: u32, callees: &mut Vec<u32>) -> bool {
    match expr {
        Expr::GpuBuiltin(_) | Expr::GpuSharedAddr(_) => true,
        Expr::Const { .. }
        | Expr::LocalGet(_)
        | Expr::GlobalGet(_)
        | Expr::MemorySize
        | Expr::LabelAddr(_)
        | Expr::ExternGlobalAddr(_)
        | Expr::FuncAddr(_) => false,
        Expr::Unary { val, .. }
        | Expr::Convert { val, .. }
        | Expr::Bitcast { val, .. }
        | Expr::Load { ptr: val, .. }
        | Expr::LocalTee { val, .. }
        | Expr::MemoryGrow { delta: val }
        | Expr::SimdUnary { val, .. }
        | Expr::SimdSplat { val, .. }
        | Expr::SimdExtractLane { vec: val, .. }
        | Expr::SimdLoadExt { ptr: val, .. } => scan_expr_gpu_internal(val, imp, callees),
        Expr::Binary { lhs, rhs, .. }
        | Expr::SimdBinary { lhs, rhs, .. }
        | Expr::SimdShift {
            vec: lhs,
            shift: rhs,
            ..
        }
        | Expr::SimdReplaceLane {
            vec: lhs, val: rhs, ..
        }
        | Expr::SimdShuffle { lhs, rhs, .. }
        | Expr::SimdLoadLane {
            ptr: lhs, vec: rhs, ..
        } => scan_expr_gpu_internal(lhs, imp, callees) | scan_expr_gpu_internal(rhs, imp, callees),
        Expr::Select {
            cond: a,
            then_val: b,
            else_val: c,
        }
        | Expr::SimdTernary { a, b, c, .. } => {
            scan_expr_gpu_internal(a, imp, callees)
                | scan_expr_gpu_internal(b, imp, callees)
                | scan_expr_gpu_internal(c, imp, callees)
        }
        Expr::Call { func_idx, args } => {
            if *func_idx >= imp {
                callees.push(*func_idx - imp);
            }
            let mut hit = false;
            for a in args {
                hit |= scan_expr_gpu_internal(a, imp, callees);
            }
            hit
        }
        // CallC targets extern_funcs, never internal module.functions.
        Expr::CallC { args, .. } => {
            let mut hit = false;
            for a in args {
                hit |= scan_expr_gpu_internal(a, imp, callees);
            }
            hit
        }
        Expr::CallIndirect { callee, args, .. } | Expr::CallCIndirect { callee, args, .. } => {
            let mut hit = scan_expr_gpu_internal(callee, imp, callees);
            for a in args {
                hit |= scan_expr_gpu_internal(a, imp, callees);
            }
            hit
        }
    }
}

fn scan_ops_gpu_internal(ops: &[Op], imp: u32, callees: &mut Vec<u32>) -> bool {
    let mut hit = false;
    for op in ops {
        match op {
            Op::GpuBarrier { .. } => hit = true,
            Op::Label { .. }
            | Op::Jmp { .. }
            | Op::StackSave { .. }
            | Op::Unreachable
            | Op::DataDrop { .. }
            | Op::MemorySize
            | Op::Const { .. }
            | Op::Nop => {}
            Op::JmpIf { cond: val, .. }
            | Op::BrTable { index: val, .. }
            | Op::GotoIndirect { target: val }
            | Op::VolatileLoad { ptr: val, .. }
            | Op::Alloca { size: val, .. }
            | Op::StackRestore { ptr: val }
            | Op::Setjmp { buf: val, .. }
            | Op::Yield { val }
            | Op::LocalSet { val, .. }
            | Op::GlobalSet { val, .. }
            | Op::MemoryGrow { delta: val }
            | Op::Drop { val } => {
                hit |= scan_expr_gpu_internal(val, imp, callees);
            }
            Op::Store { ptr: a, val: b, .. }
            | Op::VolatileStore { ptr: a, val: b, .. }
            | Op::SimdStoreLane { ptr: a, vec: b, .. }
            | Op::OverflowArith { lhs: a, rhs: b, .. }
            | Op::Longjmp { buf: a, val: b } => {
                hit |= scan_expr_gpu_internal(a, imp, callees)
                    | scan_expr_gpu_internal(b, imp, callees);
            }
            Op::MemoryCopy {
                dest: a,
                src: b,
                len: c,
            }
            | Op::MemoryFill {
                dest: a,
                val: b,
                len: c,
            }
            | Op::MemoryInit {
                dest: a,
                src: b,
                len: c,
                ..
            } => {
                hit |= scan_expr_gpu_internal(a, imp, callees)
                    | scan_expr_gpu_internal(b, imp, callees)
                    | scan_expr_gpu_internal(c, imp, callees);
            }
            Op::Block { body } | Op::Loop { body } | Op::TryTable { body, .. } => {
                hit |= scan_ops_gpu_internal(body, imp, callees);
            }
            Op::If {
                cond,
                then_body,
                else_body,
            } => {
                hit |= scan_expr_gpu_internal(cond, imp, callees)
                    | scan_ops_gpu_internal(then_body, imp, callees)
                    | scan_ops_gpu_internal(else_body, imp, callees);
            }
            Op::Switch {
                scrutinee,
                cases,
                default,
            } => {
                hit |= scan_expr_gpu_internal(scrutinee, imp, callees);
                for (_, body) in cases {
                    hit |= scan_ops_gpu_internal(body, imp, callees);
                }
                hit |= scan_ops_gpu_internal(default, imp, callees);
            }
            Op::TypeSwitch { scrutinee, cases } => {
                hit |= scan_expr_gpu_internal(scrutinee, imp, callees);
                for (_, body) in cases {
                    hit |= scan_ops_gpu_internal(body, imp, callees);
                }
            }
            Op::Await { channel, fallback } => {
                hit |= scan_expr_gpu_internal(channel, imp, callees)
                    | scan_ops_gpu_internal(fallback, imp, callees);
            }
            Op::Return { vals } | Op::Throw { args: vals, .. } => {
                for v in vals {
                    hit |= scan_expr_gpu_internal(v, imp, callees);
                }
            }
            Op::Call { func_idx, args } | Op::ReturnCall { func_idx, args } => {
                if *func_idx >= imp {
                    callees.push(*func_idx - imp);
                }
                for a in args {
                    hit |= scan_expr_gpu_internal(a, imp, callees);
                }
            }
            // ReturnCallC and CallC target extern_funcs, never internal module.functions.
            Op::ReturnCallC { args, .. } => {
                for a in args {
                    hit |= scan_expr_gpu_internal(a, imp, callees);
                }
            }
            Op::CallC { args, sret_dst, .. } => {
                for a in args {
                    hit |= scan_expr_gpu_internal(a, imp, callees);
                }
                if let Some(s) = sret_dst {
                    hit |= scan_expr_gpu_internal(s, imp, callees);
                }
            }
            Op::CallIndirect { callee, args, .. }
            | Op::ReturnCallCIndirect { callee, args, .. } => {
                hit |= scan_expr_gpu_internal(callee, imp, callees);
                for a in args {
                    hit |= scan_expr_gpu_internal(a, imp, callees);
                }
            }
            Op::CallCIndirect {
                callee,
                args,
                sret_dst,
                ..
            } => {
                hit |= scan_expr_gpu_internal(callee, imp, callees);
                for a in args {
                    hit |= scan_expr_gpu_internal(a, imp, callees);
                }
                if let Some(s) = sret_dst {
                    hit |= scan_expr_gpu_internal(s, imp, callees);
                }
            }
            Op::Atomic {
                ptr,
                val,
                replacement,
                ..
            } => {
                if let Some(e) = ptr {
                    hit |= scan_expr_gpu_internal(e, imp, callees);
                }
                if let Some(e) = val {
                    hit |= scan_expr_gpu_internal(e, imp, callees);
                }
                if let Some(e) = replacement {
                    hit |= scan_expr_gpu_internal(e, imp, callees);
                }
            }
        }
    }
    hit
}

fn slice_device_funcs_for_host(m: &mut Module) {
    if m.gpu_kernels.is_empty() && m.gpu_shared_vars.is_empty() {
        return;
    }
    let imp = m.imported_functions();
    let mut device_funcs: std::collections::HashSet<u32> =
        m.gpu_kernels.iter().map(|k| k.func_idx).collect();
    let mut call_graph: Vec<Vec<u32>> = Vec::with_capacity(m.functions.len());
    for (idx, f) in m.functions.iter().enumerate() {
        let mut callees = Vec::new();
        if scan_ops_gpu_internal(&f.body, imp, &mut callees) {
            device_funcs.insert(idx as u32);
        }
        call_graph.push(callees);
    }
    let mut changed = true;
    while changed {
        changed = false;
        for (idx, callees) in call_graph.iter().enumerate() {
            let idx_u32 = idx as u32;
            if !device_funcs.contains(&idx_u32) && callees.iter().any(|c| device_funcs.contains(c))
            {
                device_funcs.insert(idx_u32);
                changed = true;
            }
        }
    }
    m.gpu_kernels.clear();
    m.gpu_shared_vars.clear();
    for (idx, f) in m.functions.iter_mut().enumerate() {
        if device_funcs.contains(&(idx as u32)) {
            f.body.clear();
            f.body.push(Op::Unreachable);
        }
    }
}

fn compile(
    input: &[u8],
    emit_obj_only: bool,
    function_sections: bool,
    level: njvm::OptimizationLevel,
) -> Result<(TargetKind, Vec<u8>)> {
    let decoded = njvm_io::decode_module(input)?;
    let mut m = njvm_ir::computed_goto::lower_module(&decoded).map_err(|e| format!("{e:?}"))?;
    njvm_ir::verify_module(&m).map_err(|e| e.to_string())?;
    let target_kind = m.target_layout.target;
    let target = target_spec(target_kind)?;
    let embedded_gpu = if !m.gpu_kernels.is_empty() {
        let kernels = njvm::gpu_embed::compile_gpu_kernels_for_target(target, &m)
            .map_err(|e| format!("compile_gpu_kernels_for_target: {e:?}"))?;
        slice_device_funcs_for_host(&mut m);
        kernels
    } else {
        if !m.gpu_shared_vars.is_empty() {
            slice_device_funcs_for_host(&mut m);
        }
        Vec::new()
    };
    let (data, bss_size) = prepare(&mut m, emit_obj_only)?;
    let data_relocs = std::mem::take(&mut m.data_relocs);
    let data_symbols = std::mem::take(&mut m.data_symbols);
    let weak_exports = m.weak_exports.clone();
    let tls_data = std::mem::take(&mut m.tls_data);
    let tls_bss_size = m.tls_bss_size;
    njvm_ir::verify_module(&m).map_err(|e| e.to_string())?;
    let mut sections = Vec::new();
    let named_objects = data_symbols
        .iter()
        .filter(|s| !s.is_tls && s.bind_name.is_some())
        .count();
    let split_data = named_objects > 0
        && (named_objects <= MACHO_DATA_SECTIONS
            || !matches!(target.os, TargetOs::Darwin | TargetOs::Ios));

    enum SecTag {
        MonolithicData,
        MonolithicBss,
        TlsData,
        TlsBss,
        SplitObj(usize),
    }
    let mut sec_tags: Vec<SecTag> = Vec::new();

    if split_data {
        for (i, ds) in data_symbols.iter().enumerate() {
            if ds.is_tls {
                continue;
            }
            let Some(ref bname) = ds.bind_name else {
                continue;
            };
            let align = if ds.align > 0 {
                ds.align.next_power_of_two()
            } else {
                16
            };
            let sec_name = if ds.is_bss {
                if ds.is_local {
                    format!(".bss.{bname}")
                } else {
                    format!(".bss.{}", ds.name)
                }
            } else if ds.is_local {
                format!(".data.{bname}")
            } else {
                format!(".data.{}", ds.name)
            };
            let bind_opt = bound_name(ds).cloned();
            if ds.is_bss {
                sections.push(StaticDataInput::bss(sec_name, align, ds.size, bind_opt));
            } else {
                let start = ds.offset as usize;
                let end = start + ds.size as usize;
                let slice = data
                    .get(start..end)
                    .ok_or("split data symbol out of bounds")?
                    .to_vec();
                sections.push(StaticDataInput::data(sec_name, align, slice, bind_opt));
            }
            sec_tags.push(SecTag::SplitObj(i));
        }
        if m.extern_globals.iter().any(|g| g.name == "__wcc_data") {
            sections.push(StaticDataInput::data(
                ".data",
                16,
                data,
                Some("__wcc_data".into()),
            ));
            sec_tags.push(SecTag::MonolithicData);
        }
        if m.extern_globals.iter().any(|g| g.name == "__wcc_bss") {
            sections.push(StaticDataInput::bss(
                ".bss",
                16,
                bss_size.max(16),
                Some("__wcc_bss".into()),
            ));
            sec_tags.push(SecTag::MonolithicBss);
        }
    } else {
        let need_data = !data.is_empty()
            || !data_relocs.is_empty()
            || data_symbols.iter().any(|s| !s.is_tls && !s.is_bss)
            || m.extern_globals.iter().any(|g| g.name == "__wcc_data");
        let need_bss = bss_size > 0
            || data_symbols.iter().any(|s| !s.is_tls && s.is_bss)
            || m.extern_globals.iter().any(|g| g.name == "__wcc_bss");
        if need_data {
            let mut section = StaticDataInput::data(".data", 16, data, Some("__wcc_data".into()));
            section.symbol_bindings = bindings_within(&data_symbols, false);
            sections.push(section);
            sec_tags.push(SecTag::MonolithicData);
        }
        if need_bss {
            let mut section =
                StaticDataInput::bss(".bss", 16, bss_size.max(16), Some("__wcc_bss".into()));
            section.symbol_bindings = bindings_within(&data_symbols, true);
            sections.push(section);
            sec_tags.push(SecTag::MonolithicBss);
        }
    }

    let need_tdata = !tls_data.is_empty()
        || data_symbols.iter().any(|s| s.is_tls && !s.is_bss)
        || m.extern_globals.iter().any(|g| g.name == "__wcc_tdata");
    let need_tbss = tls_bss_size > 0
        || data_symbols.iter().any(|s| s.is_tls && s.is_bss)
        || m.extern_globals.iter().any(|g| g.name == "__wcc_tbss");
    if need_tdata {
        sections.push(StaticDataInput::tls_data(
            ".tdata",
            16,
            tls_data,
            Some("__wcc_tdata".into()),
        ));
        sec_tags.push(SecTag::TlsData);
    }
    if need_tbss {
        sections.push(StaticDataInput::tls_bss(
            ".tbss",
            16,
            tls_bss_size.max(16),
            Some("__wcc_tbss".into()),
        ));
        sec_tags.push(SecTag::TlsBss);
    }

    for (section, tag) in sections.iter_mut().zip(&sec_tags) {
        let (is_tls, is_bss) = match tag {
            SecTag::MonolithicData => (false, false),
            SecTag::MonolithicBss => (false, true),
            SecTag::TlsData => (true, false),
            SecTag::TlsBss => (true, true),
            SecTag::SplitObj(_) => continue,
        };
        section.align = data_symbols
            .iter()
            .filter(|s| (s.is_tls, s.is_bss) == (is_tls, is_bss))
            .map(|s| s.align)
            .fold(section.align, u32::max);
    }

    let num_attached = sections.len();
    let mut artifact =
        njvm::compile_artifact_with_options(target, &m, level, sections, function_sections)
            .map_err(|e| format!("compile_artifact_with_options: {e:?}"))?;

    let attached_start = artifact.object.sections.len() - num_attached;
    let mut data_sec_id = None;
    let mut bss_sec_id = None;
    let mut tdata_sec_id = None;
    let mut tbss_sec_id = None;
    let mut split_sec_by_ds: std::collections::HashMap<usize, SectionId> =
        std::collections::HashMap::new();
    let mut bind_to_place: std::collections::HashMap<String, (SectionId, u64)> =
        std::collections::HashMap::new();
    let mut split_data_ranges: Vec<(u64, u64, SectionId)> = Vec::new();
    let mut split_bss_ranges: Vec<(u64, u64, SectionId)> = Vec::new();

    for (k, tag) in sec_tags.into_iter().enumerate() {
        let sid = artifact.object.sections[attached_start + k].id;
        match tag {
            SecTag::MonolithicData => data_sec_id = Some(sid),
            SecTag::MonolithicBss => bss_sec_id = Some(sid),
            SecTag::TlsData => tdata_sec_id = Some(sid),
            SecTag::TlsBss => tbss_sec_id = Some(sid),
            SecTag::SplitObj(ds_idx) => {
                split_sec_by_ds.insert(ds_idx, sid);
                let ds = &data_symbols[ds_idx];
                if let Some(ref bname) = ds.bind_name {
                    bind_to_place.insert(bname.clone(), (sid, 0));
                }
                if ds.size > 0 {
                    if ds.is_bss {
                        split_bss_ranges.push((ds.offset, ds.offset + ds.size, sid));
                    } else {
                        split_data_ranges.push((ds.offset, ds.offset + ds.size, sid));
                    }
                }
            }
        }
    }
    if !split_data {
        for (is_bss, section) in [(false, data_sec_id), (true, bss_sec_id)] {
            let Some(section) = section else { continue };
            for (name, offset) in bindings_within(&data_symbols, is_bss) {
                bind_to_place.insert(name, (section, offset));
            }
        }
    }
    split_data_ranges.sort_unstable_by_key(|r| r.0);
    split_bss_ranges.sort_unstable_by_key(|r| r.0);

    let find_range = |ranges: &[(u64, u64, SectionId)], off: u64| -> Option<(SectionId, u64)> {
        let idx = ranges.partition_point(|r| r.0 <= off);
        if idx == 0 {
            return None;
        }
        let (start, end, sid) = ranges[idx - 1];
        if off >= start && off < end {
            Some((sid, off - start))
        } else {
            None
        }
    };

    for rel in data_relocs {
        let (owner_sec, owner_off) = if split_data {
            if let Some(hit) = find_range(&split_data_ranges, rel.offset) {
                hit
            } else if let Some(dsec) = data_sec_id {
                (dsec, rel.offset)
            } else {
                return Err("split data relocation offset does not match any data object".into());
            }
        } else {
            let dsec = data_sec_id.ok_or("data relocation without .data section")?;
            (dsec, rel.offset)
        };
        let target = match rel.target {
            DataRelocTarget::DataOffset(off) => {
                if split_data {
                    if let Some((tsec, toff)) = find_range(&split_data_ranges, off) {
                        RelocTarget::SectionOffset {
                            section: tsec,
                            offset: toff,
                        }
                    } else {
                        let dsec =
                            data_sec_id.ok_or("DataOffset reloc without matching split object")?;
                        RelocTarget::SectionOffset {
                            section: dsec,
                            offset: off,
                        }
                    }
                } else {
                    let dsec = data_sec_id.ok_or("DataOffset reloc without .data section")?;
                    RelocTarget::SectionOffset {
                        section: dsec,
                        offset: off,
                    }
                }
            }
            DataRelocTarget::BssOffset(off) => {
                if split_data {
                    if let Some((tsec, toff)) = find_range(&split_bss_ranges, off) {
                        RelocTarget::SectionOffset {
                            section: tsec,
                            offset: toff,
                        }
                    } else {
                        let bsec = bss_sec_id
                            .ok_or("BssOffset reloc without matching split BSS object")?;
                        RelocTarget::SectionOffset {
                            section: bsec,
                            offset: off,
                        }
                    }
                } else {
                    let bsec = bss_sec_id.ok_or("BssOffset reloc without .bss section")?;
                    RelocTarget::SectionOffset {
                        section: bsec,
                        offset: off,
                    }
                }
            }
            DataRelocTarget::LocalFunc(func_idx) => {
                let sym_id = artifact
                    .metadata
                    .functions
                    .get(func_idx as usize)
                    .ok_or("LocalFunc reloc out of range")?
                    .symbol;
                RelocTarget::LocalSymbol(sym_id)
            }
            DataRelocTarget::ExternSymbol(name) => {
                if let Some(&(section, offset)) = bind_to_place.get(&name) {
                    RelocTarget::SectionOffset { section, offset }
                } else {
                    let ext_id = artifact.intern_extern_symbol(&name, ExternSymbolKind::Data);
                    RelocTarget::ExternSymbol(ext_id)
                }
            }
        };
        artifact.add_data_reloc(owner_sec, owner_off, target, rel.addend);
    }

    for (ds_idx, ds) in data_symbols.into_iter().enumerate() {
        if ds.is_local {
            continue;
        }
        let linkage = if ds.weak {
            SymbolLinkage::Weak
        } else {
            SymbolLinkage::Global
        };
        if ds.is_tls {
            let sec = if ds.is_bss {
                tbss_sec_id.ok_or("TBSS TLS symbol without .tbss section")?
            } else {
                tdata_sec_id.ok_or("TDATA TLS symbol without .tdata section")?
            };
            artifact.define_tls_symbol(&ds.name, sec, ds.offset, ds.size, linkage);
        } else if let Some(&sec) = split_sec_by_ds.get(&ds_idx) {
            artifact.define_data_symbol(&ds.name, sec, 0, ds.size, linkage);
        } else {
            let sec = if ds.is_bss {
                bss_sec_id.ok_or("BSS data symbol without .bss section")?
            } else {
                data_sec_id.ok_or("Data symbol without .data section")?
            };
            artifact.define_data_symbol(&ds.name, sec, ds.offset, ds.size, linkage);
        }
    }

    if matches!(target.os, TargetOs::Darwin | TargetOs::Ios) {
        for (name, section) in [("__wcc_data", data_sec_id), ("__wcc_bss", bss_sec_id)] {
            if let Some(section) = section {
                name_section_start(&mut artifact, name, section);
            }
        }
    }

    attach_x87_routines(&mut artifact);

    for weak_name in &weak_exports {
        artifact.set_symbol_weak(weak_name);
    }

    if !embedded_gpu.is_empty() {
        njvm::gpu_embed::attach_gpu_kernels(&mut artifact, &embedded_gpu);
    }

    for sym in &mut artifact.object.symbols {
        if sym.linkage == SymbolLinkage::Local && sym.kind == SymbolKind::Function {
            sym.name = format!(".Lfunc{}", sym.id.0);
        }
    }
    let obj = aot_core::emit_artifact_object(&artifact)?;
    Ok((target_kind, obj))
}

#[cfg(any(test, all(target_os = "linux", target_arch = "x86_64")))]
fn find_first_existing(candidates: &[&str]) -> Option<PathBuf> {
    candidates.iter().map(PathBuf::from).find(|p| p.exists())
}

#[cfg(all(target_os = "linux", target_arch = "x86_64"))]
fn find_gcc_crt_dir() -> Option<PathBuf> {
    for base in [
        "/usr/lib/gcc/x86_64-pc-linux-gnu",
        "/usr/lib/gcc/x86_64-linux-gnu",
        "/usr/lib/gcc/x86_64-redhat-linux",
        "/usr/lib64/gcc/x86_64-suse-linux",
    ] {
        let Ok(entries) = fs::read_dir(base) else {
            continue;
        };
        let mut dirs: Vec<PathBuf> = entries
            .flatten()
            .map(|e| e.path())
            .filter(|p| p.join("crtbeginS.o").exists() || p.join("crtbegin.o").exists())
            .collect();
        dirs.sort();
        if let Some(d) = dirs.pop() {
            return Some(d);
        }
    }
    None
}

#[derive(Clone, Debug, PartialEq)]
enum LinkArg {
    Shared,
    ExportDynamic,
    Linker(OsString),
}

fn parse_link_args(args: &[OsString]) -> Result<Vec<LinkArg>> {
    let mut parsed = Vec::new();
    let mut rest = args.iter();
    while let Some(arg) = rest.next() {
        match arg.to_str() {
            Some("-shared") => parsed.push(LinkArg::Shared),
            Some("-rdynamic") => parsed.push(LinkArg::ExportDynamic),
            Some("-Xlinker") => {
                let value = rest.next().ok_or("-Xlinker requires an argument")?;
                parsed.push(LinkArg::Linker(value.clone()));
            }
            Some(flag) if flag.starts_with("-Wl,") => {
                parsed.extend(flag[4..].split(',').map(|a| LinkArg::Linker(a.into())));
            }
            _ => parsed.push(LinkArg::Linker(arg.clone())),
        }
    }
    Ok(parsed)
}

fn user_passed_gpu_rt(args: &[LinkArg]) -> bool {
    args.iter().any(|arg| match arg {
        LinkArg::Linker(a) => {
            let s = a.to_string_lossy();
            s.contains("njvm_gpu_rt")
        }
        _ => false,
    })
}

fn is_host_target(target: TargetSpec) -> bool {
    let host_os = if cfg!(target_os = "linux") {
        TargetOs::Linux
    } else if cfg!(target_os = "macos") {
        TargetOs::Darwin
    } else if cfg!(target_os = "windows") {
        TargetOs::Windows
    } else {
        return false;
    };
    let host_arch = if cfg!(target_arch = "x86_64") {
        TargetArch::X86_64
    } else if cfg!(target_arch = "aarch64") {
        TargetArch::AArch64
    } else {
        return false;
    };
    target.os == host_os && target.arch == host_arch
}

fn find_gpu_rt_lib(target: TargetSpec, args: &[LinkArg]) -> Option<PathBuf> {
    if user_passed_gpu_rt(args) {
        return None;
    }
    if let Ok(explicit) = env::var("NJVM_GPU_RT") {
        let p = PathBuf::from(explicit);
        if p.is_file() {
            return Some(p);
        }
    }
    if !is_host_target(target) {
        return None;
    }
    let exe = env::current_exe().ok()?;
    let exe_dir = exe.parent()?;
    let names: &[&str] = if target.os == TargetOs::Windows {
        &["njvm_gpu_rt.lib", "libnjvm_gpu_rt.a"]
    } else {
        &["libnjvm_gpu_rt.a"]
    };
    for name in names {
        let beside = exe_dir.join(name);
        if beside.is_file() {
            return Some(beside);
        }
    }
    if let Some(parent) = exe_dir.parent() {
        for sub in ["target/release", "target/debug"] {
            for name in names {
                let candidate = parent.join(sub).join(name);
                if candidate.is_file() {
                    return Some(candidate);
                }
            }
        }
    }
    None
}

#[cfg(all(target_os = "linux", target_arch = "x86_64"))]
fn link_linux_x86_64_mold(out: &Path, args: &[LinkArg], gpu_rt: Option<&Path>) -> Result<()> {
    let argv = linux_x86_64_linker_argv(out, args, find_gcc_crt_dir(), gpu_rt)?;
    mold_elf::driver::main(argv, "x86_64", |_target, cmdline| {
        mold_elf_x86_64::link(cmdline)
    });
    Ok(())
}

#[cfg(any(test, all(target_os = "linux", target_arch = "x86_64")))]
const LINUX_X86_64_LIBRARY_DIRS: [&str; 5] = [
    "/usr/lib/x86_64-linux-gnu",
    "/usr/lib64",
    "/usr/lib",
    "/lib64",
    "/lib",
];

#[cfg(any(test, all(target_os = "linux", target_arch = "x86_64")))]
fn find_libatomic(gcc_dir: Option<&Path>) -> Option<PathBuf> {
    let in_gcc_dir = gcc_dir
        .into_iter()
        .flat_map(|dir| ["libatomic.so", "libatomic.a"].map(|name| dir.join(name)));
    let in_library_dirs = LINUX_X86_64_LIBRARY_DIRS.iter().flat_map(|dir| {
        ["libatomic.so", "libatomic.so.1", "libatomic.a"].map(|name| Path::new(dir).join(name))
    });
    in_gcc_dir.chain(in_library_dirs).find(|p| p.exists())
}

#[cfg(all(target_os = "linux", target_arch = "x86_64"))]
fn explain_missing_libatomic(kind: TargetKind, object: &[u8], args: &[OsString]) {
    let calls_it = |bytes: &[u8]| bytes.windows(10).any(|w| w == b"\0__atomic_");
    if matches!(kind, TargetKind::LinuxX86_64)
        && find_libatomic(find_gcc_crt_dir().as_deref()).is_none()
        && (calls_it(object) || args.iter().any(|a| fs::read(a).is_ok_and(|b| calls_it(&b))))
    {
        eprintln!(
            "wcc-aot: atomics on 16-byte or odd-sized objects call libatomic, which is not installed"
        );
    }
}

#[cfg(any(test, all(target_os = "linux", target_arch = "x86_64")))]
fn linux_x86_64_linker_argv(
    out: &Path,
    args: &[LinkArg],
    gcc_dir: Option<PathBuf>,
    gpu_rt: Option<&Path>,
) -> Result<Vec<OsString>> {
    let shared = args.contains(&LinkArg::Shared);
    let crt_dirs = LINUX_X86_64_LIBRARY_DIRS;
    let find_crt = |name: &str| -> Option<PathBuf> {
        crt_dirs
            .iter()
            .map(|d| Path::new(d).join(name))
            .find(|p| p.exists())
    };
    let find_gcc = |names: [&str; 2]| -> Option<PathBuf> {
        let dir = gcc_dir.as_ref()?;
        names.iter().map(|n| dir.join(n)).find(|p| p.exists())
    };

    let mut argv: Vec<OsString> = vec![
        "wcc-aot".into(),
        "-m".into(),
        "elf_x86_64".into(),
        "--eh-frame-hdr".into(),
        "--hash-style=gnu".into(),
        "--gc-sections".into(),
        "-o".into(),
        out.as_os_str().to_os_string(),
    ];
    if shared {
        argv.push("-shared".into());
    } else {
        let dyn_linker = find_first_existing(&[
            "/lib64/ld-linux-x86-64.so.2",
            "/usr/lib/ld-linux-x86-64.so.2",
            "/lib/x86_64-linux-gnu/ld-linux-x86-64.so.2",
        ])
        .ok_or("cannot locate ld-linux-x86-64.so.2")?;
        argv.push("-dynamic-linker".into());
        argv.push(dyn_linker.into_os_string());
        argv.push("-pie".into());
        let scrt1 = find_crt("Scrt1.o")
            .or_else(|| find_crt("crt1.o"))
            .ok_or("cannot locate Scrt1.o or crt1.o")?;
        argv.push(scrt1.into_os_string());
    }
    argv.extend(find_crt("crti.o").map(PathBuf::into_os_string));
    argv.extend(find_gcc(["crtbeginS.o", "crtbegin.o"]).map(PathBuf::into_os_string));
    for arg in args {
        match arg {
            LinkArg::Shared => {}
            LinkArg::ExportDynamic => argv.push("--export-dynamic".into()),
            LinkArg::Linker(a) => argv.push(a.clone()),
        }
    }
    if let Some(rt) = gpu_rt {
        argv.push(rt.as_os_str().to_os_string());
    }
    for d in crt_dirs {
        if Path::new(d).is_dir() {
            argv.push(format!("-L{d}").into());
        }
    }
    if let Some(d) = &gcc_dir {
        argv.push(format!("-L{}", d.display()).into());
    }
    if let Some(libatomic) = find_libatomic(gcc_dir.as_deref()) {
        argv.extend(["--push-state".into(), "--as-needed".into()]);
        argv.push(libatomic.into_os_string());
        argv.push("--pop-state".into());
    }
    argv.push("-lc".into());
    argv.push("-lm".into());
    if gcc_dir
        .as_ref()
        .is_some_and(|d| d.join("libgcc.a").exists())
    {
        argv.push("-lgcc".into());
    }
    if gcc_dir
        .as_ref()
        .is_some_and(|d| d.join("libgcc_eh.a").exists())
    {
        argv.push("-lgcc_eh".into());
    } else if gcc_dir
        .as_ref()
        .is_some_and(|d| d.join("libgcc_s.so").exists())
    {
        argv.push("--as-needed".into());
        argv.push("-lgcc_s".into());
        argv.push("--no-as-needed".into());
    }
    argv.extend(find_gcc(["crtendS.o", "crtend.o"]).map(PathBuf::into_os_string));
    argv.extend(find_crt("crtn.o").map(PathBuf::into_os_string));
    Ok(argv)
}

#[cfg(all(target_os = "macos", target_arch = "aarch64"))]
fn link_macos_arm64_mold(out: &Path, args: &[LinkArg], gpu_rt: Option<&Path>) -> Result<()> {
    let sdk = env::var("SDKROOT")
        .ok()
        .filter(|s| Path::new(s).is_dir())
        .or_else(|| {
            [
                "/Library/Developer/CommandLineTools/SDKs/MacOSX.sdk",
                "/Applications/Xcode.app/Contents/Developer/Platforms/MacOSX.platform/Developer/SDKs/MacOSX.sdk",
            ]
            .into_iter()
            .find(|p| Path::new(p).is_dir())
            .map(String::from)
        })
        .ok_or("cannot locate MacOSX.sdk (set SDKROOT)")?;

    let mut argv: Vec<OsString> = vec![
        "wcc-aot".into(),
        "-dynamic".into(),
        "-arch".into(),
        "arm64".into(),
        "-platform_version".into(),
        "macos".into(),
        "14.0.0".into(),
        "14.0.0".into(),
        "-syslibroot".into(),
        sdk.into(),
        "-dead_strip_dylibs".into(),
        "-o".into(),
        out.as_os_str().to_os_string(),
    ];
    for arg in args {
        argv.push(match arg {
            LinkArg::Shared => "-dylib".into(),
            LinkArg::ExportDynamic => "-export_dynamic".into(),
            LinkArg::Linker(a) => a.clone(),
        });
    }
    if let Some(rt) = gpu_rt {
        argv.push(rt.as_os_str().to_os_string());
        argv.push("-framework".into());
        argv.push("Metal".into());
        argv.push("-framework".into());
        argv.push("Foundation".into());
        argv.push("-lobjc".into());
    }
    argv.push("-lSystem".into());

    mold_macho::driver::main(argv, std::iter::once("arm64"), |_arch, parsed| {
        mold_macho_arm64::link(parsed);
    });
    Ok(())
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
fn link_windows_x86_64_mold(out: &Path, args: &[LinkArg], gpu_rt: Option<&Path>) -> Result<()> {
    let mut argv: Vec<OsString> = vec![
        "wcc-aot".into(),
        format!("/out:{}", out.display()).into(),
        "/subsystem:console".into(),
        "/machine:x64".into(),
        "/opt:ref".into(),
        "/defaultlib:libcmt".into(),
        "/defaultlib:legacy_stdio_definitions".into(),
    ];
    for arg in args {
        argv.push(match arg {
            LinkArg::Shared => "/dll".into(),
            LinkArg::ExportDynamic => return Err("-rdynamic has no Windows equivalent".into()),
            LinkArg::Linker(a) => a.clone(),
        });
    }
    if let Some(rt) = gpu_rt {
        argv.push(rt.as_os_str().to_os_string());
    }
    if let Ok(lib) = env::var("LIB") {
        for dir in lib.split(';').filter(|s| !s.is_empty()) {
            argv.push(format!("/libpath:{dir}").into());
        }
    }
    mold_coff_x86_64::link(argv);
    Ok(())
}

fn link(kind: TargetKind, out: &Path, args: &[OsString]) -> Result<()> {
    let target = target_spec(kind)?;
    let parsed = parse_link_args(args)?;
    let gpu_rt = find_gpu_rt_lib(target, &parsed);

    #[cfg(all(target_os = "linux", target_arch = "x86_64"))]
    if target.os == TargetOs::Linux && target.arch == TargetArch::X86_64 {
        return link_linux_x86_64_mold(out, &parsed, gpu_rt.as_deref());
    }

    #[cfg(all(target_os = "macos", target_arch = "aarch64"))]
    if target.os == TargetOs::Darwin && target.arch == TargetArch::AArch64 {
        return link_macos_arm64_mold(out, &parsed, gpu_rt.as_deref());
    }

    #[cfg(all(target_os = "windows", target_arch = "x86_64"))]
    if target.os == TargetOs::Windows && target.arch == TargetArch::X86_64 {
        return link_windows_x86_64_mold(out, &parsed, gpu_rt.as_deref());
    }

    let zig_target = match (target.os, target.arch) {
        (TargetOs::Windows, TargetArch::X86_64) => "x86_64-windows-gnu",
        (TargetOs::Windows, TargetArch::AArch64) => "aarch64-windows-gnu",
        (TargetOs::Darwin, TargetArch::AArch64) => "aarch64-macos",
        (TargetOs::Darwin, TargetArch::X86_64) => "x86_64-macos",
        (TargetOs::Linux, TargetArch::X86_64) => "x86_64-linux-gnu",
        (TargetOs::Linux, TargetArch::AArch64) => "aarch64-linux-gnu",
        _ => return Err("unsupported cross-link target".into()),
    };
    drop(parsed);
    let mut cmd = Command::new("zig");
    cmd.args(["cc", "-target", zig_target]).args(args);
    if let Some(rt) = &gpu_rt {
        cmd.arg(rt);
    }
    let status = cmd
        .arg("-o")
        .arg(out)
        .status()
        .map_err(|e| format!("cannot run zig to link for {zig_target}: {e}"))?;
    if !status.success() {
        return Err("cross link failed".into());
    }
    Ok(())
}

#[cfg(unix)]
mod interrupted {
    use std::{ffi::CString, os::unix::ffi::OsStrExt, path::Path, sync::OnceLock};

    static TEMPORARY: OnceLock<CString> = OnceLock::new();

    extern "C" fn remove_temporary(signal: libc::c_int) {
        unsafe {
            if let Some(path) = TEMPORARY.get() {
                libc::unlink(path.as_ptr());
            }
            libc::signal(signal, libc::SIG_DFL);
            libc::raise(signal);
        }
    }

    pub fn remove_on_signal(path: &Path) {
        let Ok(path) = CString::new(path.as_os_str().as_bytes()) else {
            return;
        };
        if TEMPORARY.set(path).is_err() {
            return;
        }
        let handler = remove_temporary as extern "C" fn(libc::c_int) as libc::sighandler_t;
        for signal in [libc::SIGHUP, libc::SIGINT, libc::SIGTERM] {
            unsafe {
                if libc::signal(signal, handler) == libc::SIG_IGN {
                    libc::signal(signal, libc::SIG_IGN);
                }
            }
        }
    }
}

struct TemporaryObject(PathBuf);

impl TemporaryObject {
    fn create(bytes: &[u8]) -> Result<Self> {
        let moment = std::time::SystemTime::now()
            .duration_since(std::time::UNIX_EPOCH)?
            .as_nanos();
        let path = env::temp_dir().join(format!("wcc-{}-{moment}.o", std::process::id()));
        #[cfg(unix)]
        interrupted::remove_on_signal(&path);
        let file = fs::OpenOptions::new()
            .write(true)
            .create_new(true)
            .open(&path);
        let mut file = file.map_err(|e| format!("cannot create {}: {e}", path.display()))?;
        let object = Self(path);
        file.write_all(bytes)
            .map_err(|e| format!("cannot write {}: {e}", object.0.display()))?;
        Ok(object)
    }
}

impl Drop for TemporaryObject {
    fn drop(&mut self) {
        let _ = fs::remove_file(&self.0);
    }
}

fn link_program(kind: TargetKind, out: &Path, object: &[u8], args: &[OsString]) -> Result<bool> {
    let temporary = TemporaryObject::create(object)?;
    let status = Command::new(env::current_exe()?)
        .arg(format!("--link={kind:?}"))
        .arg(out)
        .arg("--")
        .arg(&temporary.0)
        .args(args)
        .status()?;
    #[cfg(all(target_os = "linux", target_arch = "x86_64"))]
    if !status.success() {
        explain_missing_libatomic(kind, object, args);
    }
    Ok(status.success())
}

fn write_object(out: &Path, bytes: &[u8]) -> Result<()> {
    fs::write(out, bytes).map_err(|e| {
        if out.is_file() {
            let _ = fs::remove_file(out);
        }
        format!("cannot write {}: {e}", out.display()).into()
    })
}

#[derive(Default)]
struct Options {
    object_only: bool,
    function_sections: bool,
    level: Option<njvm::OptimizationLevel>,
    link_only: Option<TargetKind>,
    out: PathBuf,
    link_args: Vec<OsString>,
}

fn parse_options(mut args: impl Iterator<Item = OsString>) -> Result<Options> {
    let mut options = Options::default();
    let mut out = None;
    while let Some(arg) = args.next() {
        match arg.to_str() {
            Some("-c" | "--emit-obj") => options.object_only = true,
            Some("-ffunction-sections" | "--function-sections") => options.function_sections = true,
            Some("--") => {
                options.link_args = args.by_ref().collect();
            }
            Some(flag) if flag.starts_with("-O") => {
                options.level = Some(parse_level(&flag[2..]).ok_or("unknown optimization level")?);
            }
            Some(flag) if flag.starts_with("--link=") => {
                options.link_only = Some(target_named(&flag[7..])?);
            }
            Some(flag) if flag.starts_with('-') => {
                return Err(format!("unknown argument: {flag}").into());
            }
            _ if out.is_some() => {
                return Err(format!("unexpected argument: {}", arg.to_string_lossy()).into());
            }
            _ => out = Some(PathBuf::from(arg)),
        }
    }
    options.out = out.ok_or("missing output")?;
    Ok(options)
}

fn run() -> Result<bool> {
    let options = parse_options(env::args_os().skip(1))?;
    if let Some(kind) = options.link_only {
        link(kind, &options.out, &options.link_args)?;
        return Ok(true);
    }
    let shared = options.link_args.iter().any(|a| a == "-shared");
    let object_only = options.object_only
        || matches!(
            options.out.extension().and_then(|e| e.to_str()),
            Some("o" | "obj")
        );

    let mut ir = Vec::new();
    io::stdin().read_to_end(&mut ir)?;
    let (kind, object) = compile(
        &ir,
        object_only || shared,
        options.function_sections,
        options.level.unwrap_or_else(level_from_env),
    )?;
    if object_only {
        write_object(&options.out, &object)?;
        return Ok(true);
    }
    link_program(kind, &options.out, &object, &options.link_args)
}

fn main() -> ExitCode {
    match run() {
        Ok(true) => ExitCode::SUCCESS,
        Ok(false) => ExitCode::FAILURE,
        Err(e) => {
            eprintln!("wcc-aot: {e}");
            ExitCode::FAILURE
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn os(args: &[&str]) -> Vec<OsString> {
        args.iter().map(OsString::from).collect()
    }

    #[test]
    fn linker_flags_are_unwrapped() {
        let parsed = parse_link_args(&os(&["a.o", "-Wl,-x,-y", "-Xlinker", "-z", "-lm"])).unwrap();
        let linker = |a: &str| LinkArg::Linker(a.into());
        assert_eq!(
            parsed,
            ["a.o", "-x", "-y", "-z", "-lm"].map(linker).to_vec()
        );
        assert!(parse_link_args(&os(&["-Xlinker"])).is_err());
    }

    #[test]
    fn linux_shared_object_links_libraries_before_libc() {
        let args = parse_link_args(&os(&["-shared", "-rdynamic", "a b.o", "-lfoo"])).unwrap();
        let argv =
            linux_x86_64_linker_argv(Path::new("out dir/lib.so"), &args, None, None).unwrap();
        let at = |a: &str| argv.iter().position(|x| x == a);
        assert!(at("-shared").is_some() && at("-pie").is_none() && at("-rdynamic").is_none());
        assert!(at("--export-dynamic").is_some());
        assert!(at("out dir/lib.so").is_some());
        assert!(at("a b.o") < at("-lfoo") && at("-lfoo") < at("-lc"));
    }

    #[test]
    fn linux_links_libatomic_only_when_needed_and_present() {
        let gcc_dir = env::temp_dir().join(format!("wcc-aot-libatomic-{}", std::process::id()));
        fs::create_dir_all(&gcc_dir).unwrap();
        let library = gcc_dir.join("libatomic.so");
        fs::write(&library, b"").unwrap();
        let found = find_libatomic(Some(&gcc_dir));
        let argv = linux_x86_64_linker_argv(
            Path::new("out"),
            &[LinkArg::Shared],
            Some(gcc_dir.clone()),
            None,
        )
        .unwrap();
        fs::remove_dir_all(&gcc_dir).unwrap();
        assert_eq!(found.as_deref(), Some(library.as_path()));
        let at = argv.iter().position(|a| a == library.as_os_str()).unwrap();
        assert_eq!(argv[at - 1], "--as-needed");
        assert_eq!(argv[at + 1], "--pop-state");
        assert!(at < argv.iter().position(|a| a == "-lc").unwrap());
    }

    #[test]
    fn linux_default_links_gpu_rt_before_libc() {
        let args = parse_link_args(&os(&["-shared", "prog.o"])).unwrap();
        let rt = Path::new("/tmp/libnjvm_gpu_rt.a");
        let argv =
            linux_x86_64_linker_argv(Path::new("libprog.so"), &args, None, Some(rt)).unwrap();
        let at = |a: &str| argv.iter().position(|x| x == a);
        assert!(at("--gc-sections").is_some());
        assert!(at("prog.o") < at("/tmp/libnjvm_gpu_rt.a"));
        assert!(at("/tmp/libnjvm_gpu_rt.a") < at("-lc"));
    }

    #[cfg(all(target_os = "linux", target_arch = "x86_64"))]
    #[test]
    fn linux_executable_links_gpu_rt_before_libc() {
        let args = parse_link_args(&os(&["prog.o"])).unwrap();
        let rt = Path::new("/tmp/libnjvm_gpu_rt.a");
        let argv = linux_x86_64_linker_argv(Path::new("prog"), &args, None, Some(rt)).unwrap();
        let at = |a: &str| argv.iter().position(|x| x == a);
        assert!(at("-pie").is_some());
        assert!(at("--gc-sections").is_some());
        assert!(at("prog.o") < at("/tmp/libnjvm_gpu_rt.a"));
        assert!(at("/tmp/libnjvm_gpu_rt.a") < at("-lc"));
    }

    #[test]
    fn unknown_options_are_refused() {
        assert!(parse_options(os(&["--bogus", "out"]).into_iter()).is_err());
        assert!(parse_options(os(&["out", "extra"]).into_iter()).is_err());
        assert!(parse_options(os(&["--link=Wasm32", "out"]).into_iter()).is_err());
        assert!(parse_options(os(&["-c"]).into_iter()).is_err());
        let options = parse_options(os(&["-O2", "out", "--", "-lm"]).into_iter()).unwrap();
        assert_eq!(options.link_args, os(&["-lm"]));
    }

    #[test]
    fn malformed_modules_are_errors() {
        for bytes in [&b""[..], b"abc", &[0; 64], &[0xff; 4096]] {
            assert!(compile(bytes, true, false, njvm::OptimizationLevel::O0).is_err());
        }
    }

    #[test]
    fn temporary_object_is_removed() {
        let object = TemporaryObject::create(b"x").unwrap();
        let path = object.0.clone();
        assert!(path.exists());
        drop(object);
        assert!(!path.exists());
    }

    #[test]
    fn wasm_and_wgsl_validators_smoke() {
        let empty_wasm = [0x00, 0x61, 0x73, 0x6d, 0x01, 0x00, 0x00, 0x00];
        wasmparser::Validator::new()
            .validate_all(&empty_wasm)
            .expect("empty wasm module must validate");
        let wgsl = "@compute @workgroup_size(1) fn main() {}";
        let module = naga::front::wgsl::parse_str(wgsl).expect("minimal wgsl must parse");
        let mut validator = naga::valid::Validator::new(
            naga::valid::ValidationFlags::all(),
            naga::valid::Capabilities::all(),
        );
        validator
            .validate(&module)
            .expect("minimal wgsl must validate");
    }
}
