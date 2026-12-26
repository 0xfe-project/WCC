use codegen_core::*;
use njvm_ir::*;
use std::{
    env, fs,
    io::{self, Read, Write},
    process::Command,
};
type Result<T> = std::result::Result<T, Box<dyn std::error::Error>>;

/// The optimization level named by NJVM_OPT_LEVEL, O0 when unset.
fn level_from_env() -> njvm::OptimizationLevel {
    match std::env::var("NJVM_OPT_LEVEL").unwrap_or_default().trim() {
        "1" => njvm::OptimizationLevel::O1,
        "2" => njvm::OptimizationLevel::O2,
        "3" => njvm::OptimizationLevel::O3,
        _ => njvm::OptimizationLevel::O0,
    }
}

fn prepare(m: &mut Module) -> Result<Vec<u8>> {
    // In native mode wcc records the static extent in the unused stack global.
    // A 64-bit target carries a second, immutable global holding the image base
    // (0 for a linked executable); it is never read here and is dropped below.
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
    let mut data = vec![0; size as usize];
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
    for e in &mut m.exports {
        if e.name == "main" {
            e.name = "aot_main".into();
        }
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
    Ok(data)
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
        TargetKind::Wasm32 => Err("wcc-aot requires a Native64 target layout".into()),
    }
}

fn compile(input: &[u8]) -> Result<(TargetSpec, Vec<u8>)> {
    let mut m = njvm_io::read_module(input)?;
    let data = prepare(&mut m)?;
    njvm_ir::verify_module(&m).map_err(|e| format!("{e:?}"))?;
    let target = target_spec_from_layout(m.target_layout)?;
    let level = level_from_env();
    let static_data = Some(StaticDataInput {
        section_name: ".data".into(),
        align: 16,
        bytes: data,
        bind_extern_symbol: Some("__wcc_data".into()),
    });
    let mut artifact = njvm::compile_artifact(target, &m, level, static_data)
        .map_err(|e| format!("compile_artifact: {e:?}"))?;
    // Use ordinary local labels for non-exported C functions.
    for sym in &mut artifact.object.symbols {
        if sym.linkage == SymbolLinkage::Local && sym.kind == SymbolKind::Function {
            sym.name = format!(".Lfunc{}", sym.id.0);
        }
    }
    let obj = aot_core::emit_artifact_object(&artifact)?;
    Ok((target, obj))
}

const AOT_RT_SHIM_C: &str = r#"
#include <stdlib.h>
extern int aot_main(int argc, char **argv);
int main(int argc, char **argv) { return aot_main(argc, argv); }
void aot_trap(void) { _Exit(125); }
"#;

fn main() -> Result<()> {
    let args: Vec<std::ffi::OsString> = env::args_os().skip(1).collect();
    let mut emit_obj_only = false;
    let mut out_opt: Option<std::ffi::OsString> = None;
    for a in args {
        if a == "-c" || a == "--emit-obj" {
            emit_obj_only = true;
        } else if out_opt.is_none() {
            out_opt = Some(a);
        }
    }
    let out = out_opt.ok_or("missing output")?;
    let out_path = std::path::Path::new(&out);
    if matches!(
        out_path.extension().and_then(|e| e.to_str()),
        Some("o" | "obj")
    ) {
        emit_obj_only = true;
    }

    let mut ir = Vec::new();
    io::stdin().read_to_end(&mut ir)?;
    let (target, obj_bytes) = compile(&ir)?;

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

    let status = match target.os {
        TargetOs::Linux => {
            let rt = env::current_exe()?.with_file_name("libaot_rt.a");
            let mut cmd = Command::new("cc");
            if let Ok(ld) = env::var("WCC_LINKER") {
                if !ld.trim().is_empty() {
                    cmd.arg(format!("-fuse-ld={}", ld.trim()));
                }
            }
            cmd.arg(&obj_path).arg(rt).arg("-o").arg(&out).status()
        }
        TargetOs::Windows => {
            let zig_target = match target.arch {
                TargetArch::X86_64 => "x86_64-windows-gnu",
                TargetArch::AArch64 => "aarch64-windows-gnu",
                _ => return Err("unsupported Windows arch".into()),
            };
            let shim_path = env::temp_dir().join(format!("aot-rt-{pid}.c"));
            fs::write(&shim_path, AOT_RT_SHIM_C)?;
            let st = Command::new("zig")
                .args(["cc", "-target", zig_target])
                .arg(&obj_path)
                .arg(&shim_path)
                .arg("-o")
                .arg(&out)
                .status();
            let _ = fs::remove_file(&shim_path);
            st
        }
        TargetOs::Darwin | TargetOs::Ios => {
            let shim_path = env::temp_dir().join(format!("aot-rt-{pid}.c"));
            fs::write(&shim_path, AOT_RT_SHIM_C)?;
            let st = if cfg!(target_os = "macos") {
                Command::new("cc")
                    .arg(&obj_path)
                    .arg(&shim_path)
                    .arg("-o")
                    .arg(&out)
                    .status()
            } else {
                let zig_target = match target.arch {
                    TargetArch::AArch64 => "aarch64-macos",
                    TargetArch::X86_64 => "x86_64-macos",
                    _ => return Err("unsupported Darwin arch".into()),
                };
                Command::new("zig")
                    .args(["cc", "-target", zig_target])
                    .arg(&obj_path)
                    .arg(&shim_path)
                    .arg("-o")
                    .arg(&out)
                    .status()
            };
            let _ = fs::remove_file(&shim_path);
            st
        }
        _ => return Err("unsupported link target".into()),
    };

    let _ = fs::remove_file(&obj_path);
    if !status?.success() {
        return Err("system link failed".into());
    }
    Ok(())
}
