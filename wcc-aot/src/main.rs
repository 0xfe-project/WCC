use codegen_core::*;
use njvm_ir::*;
use std::{
    env,
    ffi::OsString,
    fs,
    io::{self, Read},
    path::Path,
    process::Command,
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

/// The optimization level named by NJVM_OPT_LEVEL, O0 when unset.
fn level_from_env() -> njvm::OptimizationLevel {
    parse_level(env::var("NJVM_OPT_LEVEL").unwrap_or_default().trim())
        .unwrap_or(njvm::OptimizationLevel::O0)
}

fn prepare(m: &mut Module, emit_obj_only: bool) -> Result<(Vec<u8>, u64)> {
    // In native mode wcc records the total static extent in global 0 and the
    // start of zero-initialized globals (bss_base) in immutable global 1.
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
    // Rename user `main` -> `aot_main` and synthesize `main` wrapper + `aot_trap`
    // directly in NJVM IR when linking a standalone WCC executable.
    // For relocatable `-c` object files (e.g. linked by rustc/ld with other objects),
    // keep the user's `main` and avoid colliding `aot_main`/`aot_trap` globals.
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

fn target_spec_from_layout(layout: TargetLayout) -> Result<TargetSpec> {
    match layout.target {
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

fn compile(
    input: &[u8],
    emit_obj_only: bool,
    function_sections: bool,
    level: njvm::OptimizationLevel,
) -> Result<(TargetSpec, Vec<u8>)> {
    let mut m = njvm_io::read_module(input)?;
    let (data, bss_size) = prepare(&mut m, emit_obj_only)?;
    let data_relocs = std::mem::take(&mut m.data_relocs);
    let data_symbols = std::mem::take(&mut m.data_symbols);
    let weak_exports = std::mem::take(&mut m.weak_exports);
    let tls_data = std::mem::take(&mut m.tls_data);
    let tls_bss_size = m.tls_bss_size;
    njvm_ir::verify_module(&m).map_err(|e| format!("{e:?}"))?;
    let target = target_spec_from_layout(m.target_layout)?;
    let mut sections = Vec::new();
    let split_data = data_symbols
        .iter()
        .any(|s| !s.is_tls && s.bind_name.is_some())
        && !matches!(target.os, TargetOs::Darwin | TargetOs::Ios);

    // Track section order for O(1) lookup after attach_sections_batch.
    enum SecTag {
        MonolithicData,
        MonolithicBss,
        TlsData,
        TlsBss,
        SplitObj(usize), // index into data_symbols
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
            let bind_opt = if !ds.is_local && ds.weak {
                None
            } else {
                Some(bname.clone())
            };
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
        // Fallback monolithic sections only if code still explicitly references __wcc_data/__wcc_bss.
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
            sections.push(StaticDataInput::data(
                ".data",
                16,
                data,
                Some("__wcc_data".into()),
            ));
            sec_tags.push(SecTag::MonolithicData);
        }
        if need_bss {
            sections.push(StaticDataInput::bss(
                ".bss",
                16,
                bss_size.max(16),
                Some("__wcc_bss".into()),
            ));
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
    let mut bind_to_sec: std::collections::HashMap<String, SectionId> =
        std::collections::HashMap::new();
    // Sorted ranges (start, end, sec_id) for non-BSS split data objects to map DataReloc.offset.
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
                    bind_to_sec.insert(bname.clone(), sid);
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

    // Apply static data relocations (local data/BSS pointers, local function pointers, extern symbols).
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
                if let Some(&tsec) = bind_to_sec.get(&name) {
                    RelocTarget::SectionOffset {
                        section: tsec,
                        offset: 0,
                    }
                } else {
                    let ext_id = artifact.intern_extern_symbol(&name, ExternSymbolKind::Data);
                    RelocTarget::ExternSymbol(ext_id)
                }
            }
        };
        artifact.add_data_reloc(owner_sec, owner_off, target, rel.addend);
    }

    // Export global data/BSS/TLS symbols for cross-TU linking.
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

    for weak_name in &weak_exports {
        artifact.set_symbol_weak(weak_name);
    }

    // Use ordinary local labels for non-exported C functions.
    for sym in &mut artifact.object.symbols {
        if sym.linkage == SymbolLinkage::Local && sym.kind == SymbolKind::Function {
            sym.name = format!(".Lfunc{}", sym.id.0);
        }
    }
    let obj = aot_core::emit_artifact_object(&artifact)?;
    Ok((target, obj))
}

#[cfg(all(target_os = "linux", target_arch = "x86_64"))]
use std::path::PathBuf;

#[cfg(all(target_os = "linux", target_arch = "x86_64"))]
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

/// Link a Linux x86_64 ELF executable in-process using embedded `mold-elf-x86_64`.
#[cfg(all(target_os = "linux", target_arch = "x86_64"))]
fn link_linux_x86_64_mold(obj_path: &Path, out: &Path) -> Result<()> {
    let dyn_linker = find_first_existing(&[
        "/lib64/ld-linux-x86-64.so.2",
        "/usr/lib/ld-linux-x86-64.so.2",
        "/lib/x86_64-linux-gnu/ld-linux-x86-64.so.2",
    ])
    .ok_or("cannot locate ld-linux-x86-64.so.2")?;

    let crt_dirs = [
        "/usr/lib/x86_64-linux-gnu",
        "/usr/lib64",
        "/usr/lib",
        "/lib64",
        "/lib",
    ];
    let find_crt = |name: &str| -> Option<PathBuf> {
        crt_dirs
            .iter()
            .map(|d| Path::new(d).join(name))
            .find(|p| p.exists())
    };
    let gcc_dir = find_gcc_crt_dir();

    let scrt1 = find_crt("Scrt1.o")
        .or_else(|| find_crt("crt1.o"))
        .ok_or("cannot locate Scrt1.o or crt1.o")?;
    let crti = find_crt("crti.o");
    let crtn = find_crt("crtn.o");
    let crtbegin = gcc_dir.as_ref().and_then(|d| {
        let s = d.join("crtbeginS.o");
        if s.exists() {
            Some(s)
        } else {
            let n = d.join("crtbegin.o");
            n.exists().then_some(n)
        }
    });
    let crtend = gcc_dir.as_ref().and_then(|d| {
        let s = d.join("crtendS.o");
        if s.exists() {
            Some(s)
        } else {
            let n = d.join("crtend.o");
            n.exists().then_some(n)
        }
    });

    let mut argv: Vec<OsString> = vec![
        "wcc-aot".into(),
        "-m".into(),
        "elf_x86_64".into(),
        "--eh-frame-hdr".into(),
        "--hash-style=gnu".into(),
        "-dynamic-linker".into(),
        dyn_linker.into_os_string(),
        "-pie".into(),
        "--gc-sections".into(),
        "-o".into(),
        out.as_os_str().to_os_string(),
    ];
    for d in crt_dirs {
        if Path::new(d).is_dir() {
            argv.push(format!("-L{d}").into());
        }
    }
    if let Some(d) = &gcc_dir {
        argv.push(format!("-L{}", d.display()).into());
    }
    argv.push(scrt1.into_os_string());
    if let Some(p) = crti {
        argv.push(p.into_os_string());
    }
    if let Some(p) = crtbegin {
        argv.push(p.into_os_string());
    }
    argv.push(obj_path.as_os_str().to_os_string());
    argv.push("-lc".into());
    argv.push("-lm".into());
    if let Some(p) = crtend {
        argv.push(p.into_os_string());
    }
    if let Some(p) = crtn {
        argv.push(p.into_os_string());
    }

    mold_elf::driver::main(argv, "x86_64", |_target, cmdline| {
        mold_elf_x86_64::link(cmdline)
    });
    Ok(())
}

/// Link a macOS AArch64 Mach-O executable in-process using embedded `mold-macho-arm64`.
#[cfg(all(target_os = "macos", target_arch = "aarch64"))]
fn link_macos_arm64_mold(obj_path: &Path, out: &Path) -> Result<()> {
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

    let argv: Vec<OsString> = vec![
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
        "-o".into(),
        out.as_os_str().to_os_string(),
        obj_path.as_os_str().to_os_string(),
        "-lSystem".into(),
    ];

    mold_macho::driver::main(argv, std::iter::once("arm64"), |_arch, parsed| {
        mold_macho_arm64::link(parsed);
    });
    Ok(())
}

/// Link a Windows x86_64 PE/COFF executable in-process using embedded `mold-coff-x86_64`.
#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
fn link_windows_x86_64_mold(obj_path: &Path, out: &Path) -> Result<()> {
    let mut argv: Vec<OsString> = vec![
        "wcc-aot".into(),
        format!("/out:{}", out.display()).into(),
        "/subsystem:console".into(),
        "/machine:x64".into(),
        "/defaultlib:libcmt".into(),
        "/defaultlib:legacy_stdio_definitions".into(),
        obj_path.as_os_str().to_os_string(),
    ];
    if let Ok(lib) = env::var("LIB") {
        for dir in lib.split(';').filter(|s| !s.is_empty()) {
            argv.push(format!("/libpath:{dir}").into());
        }
    }
    mold_coff_x86_64::link(argv);
    Ok(())
}

fn main() -> Result<()> {
    let args: Vec<OsString> = env::args_os().skip(1).collect();
    let mut emit_obj_only = false;
    let mut function_sections = false;
    let mut level_flag = None;
    let mut out_opt: Option<OsString> = None;
    for a in args {
        if a == "-c" || a == "--emit-obj" {
            emit_obj_only = true;
        } else if a == "-ffunction-sections" || a == "--function-sections" {
            function_sections = true;
        } else if let Some(digit) = a.to_str().and_then(|flag| flag.strip_prefix("-O")) {
            level_flag = Some(parse_level(digit).ok_or("unknown optimization level")?);
        } else if out_opt.is_none() {
            out_opt = Some(a);
        }
    }
    let out = out_opt.ok_or("missing output")?;
    let out_path = Path::new(&out);
    if matches!(
        out_path.extension().and_then(|e| e.to_str()),
        Some("o" | "obj")
    ) {
        emit_obj_only = true;
    }

    let mut ir = Vec::new();
    io::stdin().read_to_end(&mut ir)?;
    let (target, obj_bytes) = compile(
        &ir,
        emit_obj_only,
        function_sections,
        level_flag.unwrap_or_else(level_from_env),
    )?;

    if emit_obj_only {
        fs::write(out_path, &obj_bytes)?;
        return Ok(());
    }

    let ext = match target.os {
        TargetOs::Windows => "obj",
        _ => "o",
    };
    let pid = std::process::id();
    let obj_path = env::temp_dir().join(format!("program-{pid}.{ext}"));
    fs::write(&obj_path, &obj_bytes)?;

    // Native host linking uses embedded mold (zero dependency on system cc/ld).
    #[cfg(all(target_os = "linux", target_arch = "x86_64"))]
    if target.os == TargetOs::Linux && target.arch == TargetArch::X86_64 {
        let res = link_linux_x86_64_mold(&obj_path, out_path);
        let _ = fs::remove_file(&obj_path);
        return res;
    }

    #[cfg(all(target_os = "macos", target_arch = "aarch64"))]
    if target.os == TargetOs::Darwin && target.arch == TargetArch::AArch64 {
        let res = link_macos_arm64_mold(&obj_path, out_path);
        let _ = fs::remove_file(&obj_path);
        return res;
    }

    #[cfg(all(target_os = "windows", target_arch = "x86_64"))]
    if target.os == TargetOs::Windows && target.arch == TargetArch::X86_64 {
        let res = link_windows_x86_64_mold(&obj_path, out_path);
        let _ = fs::remove_file(&obj_path);
        return res;
    }

    // Cross-target fallback (when target != host OS/arch): use zig cc with bundled cross CRT.
    let zig_target = match (target.os, target.arch) {
        (TargetOs::Windows, TargetArch::X86_64) => "x86_64-windows-gnu",
        (TargetOs::Windows, TargetArch::AArch64) => "aarch64-windows-gnu",
        (TargetOs::Darwin, TargetArch::AArch64) => "aarch64-macos",
        (TargetOs::Darwin, TargetArch::X86_64) => "x86_64-macos",
        (TargetOs::Linux, TargetArch::X86_64) => "x86_64-linux-gnu",
        (TargetOs::Linux, TargetArch::AArch64) => "aarch64-linux-gnu",
        _ => {
            let _ = fs::remove_file(&obj_path);
            return Err("unsupported cross-link target".into());
        }
    };
    let status = Command::new("zig")
        .args(["cc", "-target", zig_target])
        .arg(&obj_path)
        .arg("-o")
        .arg(&out)
        .status();
    let _ = fs::remove_file(&obj_path);
    if !status?.success() {
        return Err("cross link failed".into());
    }
    Ok(())
}
