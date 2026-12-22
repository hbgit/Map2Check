/**
 * Copyright (C) 2014 - 2020 Map2Check tool
 * This file is part of the Map2Check tool, and is made available under
 * the terms of the GNU General Public License version 2.
 *
 * LLVM -> NCSA
 *
 * SPDX-License-Identifier: (GPL-2.0 AND NCSA)
 **/

#include "NonDetPass.hpp"

#include <memory>
#include <string>
#include <vector>

#include <llvm/BinaryFormat/Dwarf.h>
#include <llvm/IR/DebugInfoMetadata.h>
#include <llvm/IR/Module.h>
#include <llvm/Passes/PassBuilder.h>
#include <llvm/Passes/PassPlugin.h>
#include <llvm/Support/CommandLine.h>

/* The function to analyse when the program has no main() of its own (issue
 * #72: a library, `--entry-function soma`). NonDetPass builds a harness that
 * calls it with unconstrained arguments, and the frontend makes the harness
 * the entry function of the other passes (Caller::callPass). */
static llvm::cl::opt<std::string> HarnessTarget(
    "m2c-harness-target",
    llvm::cl::desc("Build " "__map2check_entry_harness__ calling this function "
                   "with nondeterministic arguments"),
    llvm::cl::init(""));

using llvm::CastInst;
using llvm::dyn_cast;
using llvm::IRBuilder;
using std::make_unique;
using llvm::Twine;

namespace {
inline Instruction *BBIteratorToInst(BasicBlock::iterator i) {
  Instruction *pointer = reinterpret_cast<Instruction *>(&*i);
  return pointer;
}
}  // namespace

namespace {

/** Names the benchmarks use for "prune this path", implemented as an abort.
 *
 * `__VERIFIER_assume` is usually only declared, and the call-site rewriting
 * below handles that. These are DEFINED in the program -- the SV-COMP sources
 * carry their own body:
 *
 *     void assume_abort_if_not(int cond) { if (!cond) abort(); }
 *
 * so renaming them would collide with the runtime's own definition. The body
 * is replaced instead, which reaches every call site at once. */
const char *const kAssumeByAbort[] = {"assume_abort_if_not",
                                      "assume_abort_if_not_",
                                      "__VERIFIER_assume",
                                      // The XCSP family spells it this way,
                                      // and spelling was the whole difference:
                                      // 59 of 59 XCSP tasks answered
                                      // "program correct" in two seconds
                                      // because the first failing assumption
                                      // aborted the run, and every one of
                                      // those programs has a reachable bug.
                                      // Same defect as the name above, missed
                                      // for being one word shorter.
                                      "assume"};

/** Rewrites such a function to a real assume. Returns true if it rewrote.
 *
 * Aborting on a failed assumption is not merely slow, it is wrong twice over.
 * KLEE runs here with --exit-on-error-type=Abort, so the FIRST path that
 * violates an assumption halts the whole search -- discarding every path not
 * yet explored. And the abort leaves an abort.err behind that looks exactly
 * like a real violation, which is how a path the competition considers out of
 * scope came back as a test case: one measured suite carried 25 inputs and
 * covered 0.0%.
 *
 * Measured over the 818-task Cover-Error corpus, the categories saturated with
 * this idiom are the ones with no recall at all -- Sequentialized 86% of tasks
 * and 0 confirmed, Floats 82% and 0, Arrays 71% and 1. */
bool rewriteAssumeToPrune(Function &F) {
  if (F.isDeclaration()) return false;
  bool named = false;
  for (const char *candidate : kAssumeByAbort) {
    if (F.getName() == candidate) {
      named = true;
      break;
    }
  }
  if (!named) return false;
  // The signature check carries more weight now that a name as generic as
  // "assume" is on the list: void(int) is the assumption idiom's shape, and a
  // function called assume with any other shape is something else and is left
  // alone.
  if (F.arg_size() != 1 || !F.getArg(0)->getType()->isIntegerTy()) return false;
  if (!F.getReturnType()->isVoidTy()) return false;

  LLVMContext &ctx = F.getContext();
  llvm::Type *int32 = llvm::Type::getInt32Ty(ctx);
  llvm::Value *condition = F.getArg(0);

  F.deleteBody();
  BasicBlock *entry = BasicBlock::Create(ctx, "entry", &F);
  IRBuilder<> builder(entry);
  llvm::FunctionCallee assume = F.getParent()->getOrInsertFunction(
      "map2check_assume", llvm::Type::getVoidTy(ctx), int32);
  builder.CreateCall(assume, {builder.CreateSExtOrTrunc(condition, int32)});
  builder.CreateRetVoid();
  llvm::errs() << "[map2check] rewrote " << F.getName()
               << " to prune the path instead of aborting\n";
  return true;
}

/** Rewrites the program's own calls to abort() into path pruning. Returns how
 * many it rewrote.
 *
 * In SV-COMP, abort() is not an error -- reach_error is the only one -- it is
 * how a program discards a path, and the benchmarks write that assumption
 * inline as well as through assume_abort_if_not:
 *
 *     i2 = init();
 *     if(!(i2)) {abort();}
 *
 * KLEE runs with --exit-on-error-type=Abort, so the first path violating such
 * an assumption ended the whole search, with exit status 0, and the run
 * answered TRUE for a program whose bug lay further on. Measured: every wrong
 * TRUE of the tacasv2 control arm in the R15 Cover-Error sample (the
 * seq-mthreaded/pals_* family and float-benchs/sin_interpolated_index-1).
 *
 * This runs on the user's module before the runtime is linked, so every abort
 * here is the program's; the runtime's own abort (the one that signals a
 * recorded violation) is never touched. A violation is still reported the same
 * way: TargetPass instruments reach_error itself, so a `{reach_error();
 * abort();}` records the violation before the rewritten abort is reached. */
unsigned rewriteAbortCallsToPrune(Function &F) {
  std::vector<CallInst *> aborts;
  for (BasicBlock &block : F) {
    for (Instruction &instruction : block) {
      if (CallInst *call = dyn_cast<CallInst>(&instruction)) {
        Function *callee = call->getCalledFunction();
        if (callee != nullptr && callee->getName() == "abort" &&
            call->arg_size() == 0) {
          aborts.push_back(call);
        }
      }
    }
  }
  if (aborts.empty()) return 0;

  LLVMContext &ctx = F.getContext();
  llvm::Type *int32 = llvm::Type::getInt32Ty(ctx);
  llvm::FunctionCallee assume = F.getParent()->getOrInsertFunction(
      "map2check_assume", llvm::Type::getVoidTy(ctx), int32);
  for (CallInst *call : aborts) {
    IRBuilder<> builder(call);
    llvm::CallInst *pruned =
        builder.CreateCall(assume, {llvm::ConstantInt::get(int32, 0)});
    pruned->setDebugLoc(call->getDebugLoc());
    call->eraseFromParent();
  }
  llvm::errs() << "[map2check] rewrote " << aborts.size() << " abort() call(s)"
               << " in " << F.getName() << " to prune the path\n";
  return aborts.size();
}

/* The size in bytes of the object a pointer parameter points to, from the
 * function's debug info: parameter `index` (0-based) of `F`. 0 when the
 * debug info says nothing (no -g, void *, an incomplete type). */
uint64_t pointeeSize(const Function &F, unsigned index) {
  const llvm::DISubprogram *sp = F.getSubprogram();
  if (sp == nullptr || sp->getType() == nullptr) return 0;
  llvm::DITypeRefArray types = sp->getType()->getTypeArray();
  if (index + 1 >= types.size()) return 0;  // [0] is the return type
  const llvm::DIType *type = types[index + 1];
  auto strip = [](const llvm::DIType *t) {
    while (const auto *d = llvm::dyn_cast_or_null<llvm::DIDerivedType>(t)) {
      const unsigned tag = d->getTag();
      if (tag != llvm::dwarf::DW_TAG_typedef &&
          tag != llvm::dwarf::DW_TAG_const_type &&
          tag != llvm::dwarf::DW_TAG_volatile_type &&
          tag != llvm::dwarf::DW_TAG_restrict_type)
        break;
      t = d->getBaseType();
    }
    return t;
  };
  type = strip(type);
  const auto *pointer = llvm::dyn_cast_or_null<llvm::DIDerivedType>(type);
  if (pointer == nullptr ||
      pointer->getTag() != llvm::dwarf::DW_TAG_pointer_type)
    return 0;
  const llvm::DIType *pointee = strip(pointer->getBaseType());
  if (pointee == nullptr) return 0;
  return pointee->getSizeInBits() / 8;
}

/* Builds `int __map2check_entry_harness__(void)`, which calls `target` once
 * with unconstrained arguments -- an arbitrary caller:
 *   - integers, bool, float and double: __VERIFIER_nondet_* of that width,
 *     modelled below like any other nondet call;
 *   - a pointer: the address of a fresh object of the pointee's size (from
 *     the debug info; 8 bytes when it has none), with nondeterministic
 *     contents (__VERIFIER_nondet_memory). An alloca, not a malloc: the
 *     harness's own objects must not read as leaks. One object per pointer,
 *     so a function that indexes past it is flagged -- the caller is assumed
 *     to pass a pointer to one object, not to an array;
 *   - a byval aggregate: the same, of the aggregate's type.
 * Returns false, and builds nothing, for a parameter it cannot model. */
bool buildEntryHarness(Function &target) {
  llvm::Module *M = target.getParent();
  LLVMContext &ctx = M->getContext();
  llvm::Type *i32 = llvm::Type::getInt32Ty(ctx);
  llvm::Type *i64 = llvm::Type::getInt64Ty(ctx);
  llvm::Type *ptr = llvm::PointerType::get(ctx, 0);
  const llvm::DataLayout &DL = M->getDataLayout();
  if (M->getFunction("__map2check_entry_harness__") != nullptr) return true;

  Function *harness = Function::Create(
      llvm::FunctionType::get(i32, false), llvm::GlobalValue::ExternalLinkage,
      "__map2check_entry_harness__", M);
  BasicBlock *entry = BasicBlock::Create(ctx, "entry", harness);
  IRBuilder<> builder(entry);
  llvm::FunctionCallee fillMemory = M->getOrInsertFunction(
      "__VERIFIER_nondet_memory", llvm::Type::getVoidTy(ctx), ptr, i64);

  std::vector<Value *> args;
  for (llvm::Argument &arg : target.args()) {
    llvm::Type *type = arg.getType();
    const char *nondet = nullptr;
    if (type->isIntegerTy(1)) nondet = "__VERIFIER_nondet_bool";
    else if (type->isIntegerTy(8)) nondet = "__VERIFIER_nondet_char";
    else if (type->isIntegerTy(16)) nondet = "__VERIFIER_nondet_short";
    else if (type->isIntegerTy(32)) nondet = "__VERIFIER_nondet_int";
    else if (type->isIntegerTy(64)) nondet = "__VERIFIER_nondet_long";
    else if (type->isFloatTy()) nondet = "__VERIFIER_nondet_float";
    else if (type->isDoubleTy()) nondet = "__VERIFIER_nondet_double";
    if (nondet != nullptr) {
      llvm::FunctionCallee f = M->getOrInsertFunction(nondet, type);
      args.push_back(builder.CreateCall(f));
      continue;
    }
    if (type->isPointerTy()) {
      llvm::Type *object = arg.getParamByValType();
      uint64_t size = object != nullptr ? DL.getTypeAllocSize(object)
                                        : pointeeSize(target, arg.getArgNo());
      if (size == 0) size = 8;
      Value *slot = builder.CreateAlloca(llvm::ArrayType::get(
          llvm::Type::getInt8Ty(ctx), size));
      builder.CreateCall(fillMemory, {slot, llvm::ConstantInt::get(i64, size)});
      args.push_back(slot);
      continue;
    }
    llvm::errs() << "[map2check] cannot build a harness for " << target.getName()
                 << ": parameter " << arg.getArgNo() << " has a type it does "
                 << "not model\n";
    harness->eraseFromParent();
    return false;
  }
  builder.CreateCall(target.getFunctionType(), &target, args);
  builder.CreateRet(llvm::ConstantInt::get(i32, 0));
  llvm::errs() << "[map2check] entry harness: " << target.getName() << " with "
               << args.size() << " nondeterministic argument(s)\n";
  return true;
}

}  // namespace

PreservedAnalyses NonDetPass::run(Function &F,
                                  llvm::FunctionAnalysisManager &AM) {
  // Appended to the module, so the pass manager reaches it after F, and every
  // pass of the pipeline runs on it like on any other function.
  if (!HarnessTarget.empty() && F.getName() == HarnessTarget &&
      !F.isDeclaration()) {
    buildEntryHarness(F);
  }

  // Before anything else: this replaces the whole body, so instrumenting the
  // old one first would be work thrown away.
  if (rewriteAssumeToPrune(F)) {
    return PreservedAnalyses::none();
  }

  rewriteAbortCallsToPrune(F);

  this->nonDetFunctions = make_unique<NonDetFunctions>(&F, &F.getContext());
  bool initializedFunctionName = false;
  for (Function::iterator bb = F.begin(), e = F.end(); bb != e; ++bb) {
    for (BasicBlock::iterator i = bb->begin(), e = bb->end(); i != e; ++i) {
      if (!initializedFunctionName) {
        IRBuilder<> builder(BBIteratorToInst(i));
        this->functionName = builder.CreateGlobalStringPtr(F.getName());
        initializedFunctionName = true;
      }
      if (CallInst *callInst = dyn_cast<CallInst>(&*i)) {
        currentInstruction = i;
        this->runOnCallInstruction(callInst, &F.getContext());
      }
    }
  }
  return PreservedAnalyses::none();
}

namespace {
#define CALL_IF_HELPER(type, nondet_type, c_type)                             \
  if ((calleeFunction->getName() == ("__VERIFIER_nondet_" #c_type))) {        \
    this->instrumentNonDet(NonDetType::nondet_type, calleeFunction);          \
    this->instrumentNonDet##type(callInst, Ctx);                              \
  } else if ((calleeFunction->getName() == ("map2check_non_det_" #c_type))) { \
    this->instrumentNonDet##type(callInst, Ctx);                              \
  }
}  // namespace

void NonDetPass::runOnCallInstruction(CallInst *callInst, LLVMContext *Ctx) {
  Function *calleeFunction = callInst->getCalledFunction();

  if (calleeFunction == NULL) {
    Value *v = callInst->getCalledOperand();
    calleeFunction = dyn_cast<Function>(v->stripPointerCasts());
    if (calleeFunction == NULL) {
      return;
    }
  }

  // TODO(rafa.sa.xp@gmail.com): Should not rename __VERIFIER functions
  // clang-format
  if (true) {
    CALL_IF_HELPER(Integer, INTEGER, int)
  }
  CALL_IF_HELPER(Unsigned, UNSIGNED, unsigned)
  CALL_IF_HELPER(Char, CHAR, char)
  CALL_IF_HELPER(Pointer, POINTER, pointer)
  CALL_IF_HELPER(Long, LONG, long)
  CALL_IF_HELPER(Ushort, USHORT, ushort)
  CALL_IF_HELPER(Short, SHORT, short)
  CALL_IF_HELPER(Ulong, ULONG, ulong)
  CALL_IF_HELPER(Bool, BOOL, bool)
  CALL_IF_HELPER(Uchar, UCHAR, uchar)
  CALL_IF_HELPER(Pchar, PCHAR, pchar)
  CALL_IF_HELPER(Size_t, SIZE_T, size_t)
  CALL_IF_HELPER(Loff_t, LOFF_T, loff_t)
  CALL_IF_HELPER(Sector_t, SECTOR_T, sector_t)
  CALL_IF_HELPER(Uint, UINT, uint)
  CALL_IF_HELPER(Double, DOUBLE, double)
  // Issue #74. Unmodeled, each of these stayed an external call KLEE could
  // not resolve ("failed external call: __VERIFIER_nondet_ulonglong"), which
  // killed every path through it: all of Intel-TDX and most of Floats came
  // back UNKNOWN with zero completed paths.
  CALL_IF_HELPER(Float, FLOAT, float)
  CALL_IF_HELPER(Longlong, LONGLONG, longlong)
  CALL_IF_HELPER(Ulonglong, ULONGLONG, ulonglong)
  CALL_IF_HELPER(U8, U8, u8)
  CALL_IF_HELPER(U16, U16, u16)
  CALL_IF_HELPER(U32, U32, u32)

  // Renamed only: it returns nothing to log at the call site, so the runtime
  // logs the bytes it writes (map2check_non_det_memory).
  if (calleeFunction->getName() == "__VERIFIER_nondet_memory") {
    this->instrumentNonDet(NonDetType::MEMORY, calleeFunction);
  }

  if ((calleeFunction->getName() == "__VERIFIER_assume")) {
    this->instrumentNonDet(NonDetType::ASSUME, calleeFunction);
  } else if ((calleeFunction->getName() == "verifier.assume")) {
    this->instrumentNonDet(NonDetType::CRAB_ASSUME, calleeFunction);
  } else if ((calleeFunction->getName() == "map2check_assume")) {
    // TODO(rafa.sa.xp@gmail.com): Implement method
  }
  // clang-format on
}

namespace {
/** Gives `callee` the runtime's name `name`. When the module already has a
 * function by that name of the same type, the calls are redirected to it
 * instead: renaming onto an occupied name makes LLVM suffix it
 * (map2check_assume.1), a symbol the runtime does not define. That happens
 * when rewriteAbortCallsToPrune has declared map2check_assume before the
 * program's own __VERIFIER_assume is reached: the native builds failed to link
 * and the run answered UNKNOWN (review of #73). */
void adoptRuntimeName(Function *callee, const std::string &name) {
  Function *existing = callee->getParent()->getFunction(name);
  if (existing != nullptr && existing != callee &&
      existing->getFunctionType() == callee->getFunctionType()) {
    callee->replaceAllUsesWith(existing);
    return;
  }
  callee->setName(name);
}

#define INSTRUMENT_CASE_HELPER(nondet_type, c_type)              \
  case (NonDetType::nondet_type): {                              \
    adoptRuntimeName(calleeFunction, "map2check_non_det_" #c_type); \
    break;                                                       \
  }
}  // namespace
void NonDetPass::instrumentNonDet(NonDetType nonDetType,
                                  Function *calleeFunction) {
  switch (nonDetType) {
    INSTRUMENT_CASE_HELPER(INTEGER, int)
    INSTRUMENT_CASE_HELPER(UNSIGNED, unsigned)
    INSTRUMENT_CASE_HELPER(CHAR, char)
    INSTRUMENT_CASE_HELPER(POINTER, pointer)
    INSTRUMENT_CASE_HELPER(LONG, long)
    INSTRUMENT_CASE_HELPER(USHORT, ushort)
    INSTRUMENT_CASE_HELPER(SHORT, short)
    INSTRUMENT_CASE_HELPER(ULONG, ulong)
    INSTRUMENT_CASE_HELPER(BOOL, bool)
    INSTRUMENT_CASE_HELPER(UCHAR, uchar)
    INSTRUMENT_CASE_HELPER(PCHAR, pchar)
    INSTRUMENT_CASE_HELPER(SIZE_T, size_t)
    INSTRUMENT_CASE_HELPER(LOFF_T, loff_t)
    INSTRUMENT_CASE_HELPER(SECTOR_T, sector_t)
    INSTRUMENT_CASE_HELPER(UINT, uint)
    INSTRUMENT_CASE_HELPER(DOUBLE, double)
    INSTRUMENT_CASE_HELPER(FLOAT, float)
    INSTRUMENT_CASE_HELPER(LONGLONG, longlong)
    INSTRUMENT_CASE_HELPER(ULONGLONG, ulonglong)
    INSTRUMENT_CASE_HELPER(U8, u8)
    INSTRUMENT_CASE_HELPER(U16, u16)
    INSTRUMENT_CASE_HELPER(U32, u32)
    INSTRUMENT_CASE_HELPER(MEMORY, memory)
    case (NonDetType::ASSUME): {
      adoptRuntimeName(calleeFunction, "map2check_assume");
      break;
    }
    case (NonDetType::CRAB_ASSUME): {
      adoptRuntimeName(calleeFunction, "map2check_crab_assume");
      break;
    }
  }
}

namespace {
#define NONDET_IMPL_HELPER_POINTER(type)                                    \
  void NonDetPass::instrumentNonDet##type(CallInst *callInst,               \
                                          LLVMContext *Ctx) {               \
    auto j = this->currentInstruction;                                      \
    j++;                                                                    \
    IRBuilder<> builder(BBIteratorToInst(j));                               \
    Value *function_llvm = this->getFunctionNameValue();                    \
    Value *cast = builder.CreatePtrToInt(callInst, Type::getInt32Ty(*Ctx)); \
    DebugInfo debugInfo(Ctx, callInst);                                     \
    Value *args[] = {debugInfo.getLineNumberValue(),                        \
                     debugInfo.getScopeNumberValue(), cast, function_llvm}; \
    FunctionCallee NonDetFunction =                                              \
        this->nonDetFunctions->getNonDet##type##Function();                 \
    builder.CreateCall(NonDetFunction, args);                               \
  }

#define NONDET_IMPL_HELPER_CAST(type)                                        \
  void NonDetPass::instrumentNonDet##type(CallInst *callInst,                \
                                          LLVMContext *Ctx) {                \
    auto j = this->currentInstruction;                                       \
    j++;                                                                     \
    IRBuilder<> builder(BBIteratorToInst(j));                                \
    Value *function_llvm = this->getFunctionNameValue();                     \
    Twine bitcast("map2check_nondet_cast_" #type);                           \
    Value *castInteger =                                                     \
        CastInst::CreateIntegerCast(callInst, Type::getInt32Ty(*Ctx), false, \
                                    bitcast, BBIteratorToInst(j));           \
    DebugInfo debugInfo(Ctx, callInst);                                      \
    Value *args[] = {debugInfo.getLineNumberValue(),                         \
                     debugInfo.getScopeNumberValue(), castInteger,           \
                     function_llvm};                                         \
    FunctionCallee NonDetFunction =                                               \
        this->nonDetFunctions->getNonDet##type##Function();                  \
    builder.CreateCall(NonDetFunction, args);                                \
  }

#define NONDET_IMPL_HELPER(type)                                \
  void NonDetPass::instrumentNonDet##type(CallInst *callInst,   \
                                          LLVMContext *Ctx) {   \
    auto j = this->currentInstruction;                          \
    j++;                                                        \
    IRBuilder<> builder(BBIteratorToInst(j));                   \
    Value *function_llvm = this->getFunctionNameValue();        \
    DebugInfo debugInfo(Ctx, callInst);                         \
    Value *args[] = {debugInfo.getLineNumberValue(),            \
                     debugInfo.getScopeNumberValue(), callInst, \
                     function_llvm};                            \
    FunctionCallee NonDetFunction =                                  \
        this->nonDetFunctions->getNonDet##type##Function();     \
    builder.CreateCall(NonDetFunction, args);                   \
  }
/* Widened to double: the log keeps one floating-point member. */
#define NONDET_IMPL_HELPER_FLOAT(type)                                      \
  void NonDetPass::instrumentNonDet##type(CallInst *callInst,               \
                                          LLVMContext *Ctx) {               \
    auto j = this->currentInstruction;                                      \
    j++;                                                                    \
    IRBuilder<> builder(BBIteratorToInst(j));                               \
    Value *function_llvm = this->getFunctionNameValue();                    \
    Value *widened =                                                        \
        builder.CreateFPExt(callInst, Type::getDoubleTy(*Ctx));             \
    DebugInfo debugInfo(Ctx, callInst);                                     \
    Value *args[] = {debugInfo.getLineNumberValue(),                        \
                     debugInfo.getScopeNumberValue(), widened,              \
                     function_llvm};                                        \
    FunctionCallee NonDetFunction =                                         \
        this->nonDetFunctions->getNonDet##type##Function();                 \
    builder.CreateCall(NonDetFunction, args);                               \
  }
}  // namespace

NONDET_IMPL_HELPER(Integer)
NONDET_IMPL_HELPER(Unsigned)
NONDET_IMPL_HELPER(Uint)
NONDET_IMPL_HELPER(Double)
NONDET_IMPL_HELPER_FLOAT(Float)
NONDET_IMPL_HELPER(Longlong)
NONDET_IMPL_HELPER(Ulonglong)
NONDET_IMPL_HELPER(U32)
NONDET_IMPL_HELPER_CAST(U8)
NONDET_IMPL_HELPER_CAST(U16)
NONDET_IMPL_HELPER_CAST(Char)
NONDET_IMPL_HELPER_CAST(Ushort)
NONDET_IMPL_HELPER_CAST(Short)
NONDET_IMPL_HELPER_CAST(Long)
NONDET_IMPL_HELPER_CAST(Ulong)
NONDET_IMPL_HELPER_CAST(Bool)
NONDET_IMPL_HELPER_CAST(Uchar)
NONDET_IMPL_HELPER_CAST(Size_t)
NONDET_IMPL_HELPER_CAST(Loff_t)
NONDET_IMPL_HELPER_CAST(Sector_t)
NONDET_IMPL_HELPER_POINTER(Pchar)
NONDET_IMPL_HELPER_POINTER(Pointer)

// --- New Pass Manager plugin registration ---
extern "C" LLVM_ATTRIBUTE_WEAK ::llvm::PassPluginLibraryInfo
llvmGetPassPluginInfo() {
  return {LLVM_PLUGIN_API_VERSION, "NonDetPass", LLVM_VERSION_STRING,
          [](llvm::PassBuilder& PB) {
            PB.registerPipelineParsingCallback(
                [](llvm::StringRef Name, llvm::FunctionPassManager& FPM,
                   llvm::ArrayRef<llvm::PassBuilder::PipelineElement>) {
                  if (Name == "nondet-pass") {
                    FPM.addPass(NonDetPass());
                    return true;
                  }
                  return false;
                });
          }};
}
