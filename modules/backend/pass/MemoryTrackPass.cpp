/**
 * Copyright (C) 2014 - 2020 Map2Check tool
 * This file is part of the Map2Check tool, and is made available under
 * the terms of the GNU General Public License version 2.
 *
 * LLVM -> NCSA
 *
 * SPDX-License-Identifier: (GPL-2.0 AND NCSA)
 **/

#include "MemoryTrackPass.hpp"

#include <cstdlib>
#include <string>
#include <vector>

#include <llvm/ADT/StringExtras.h>
#include <llvm/Analysis/ValueTracking.h>
#include <llvm/IR/IntrinsicInst.h>
#include <llvm/Passes/PassBuilder.h>
#include <llvm/Passes/PassPlugin.h>
#include <llvm/Support/CommandLine.h>

static llvm::cl::opt<std::string> MemTrackEntryFunction(
    "m2c-entry-function",
    llvm::cl::desc("Name of the entry function for MemoryTrackPass"),
    llvm::cl::init("main"));

static llvm::cl::opt<bool> WasmMode(
    "wasm-mode",
    llvm::cl::desc("Check the linear memory of a module lifted by wasm2c"),
    llvm::cl::init(false));

// using namespace llvm;
using llvm::AllocaInst;
using llvm::APInt;
using llvm::Argument;
using llvm::BasicBlock;
using llvm::CallInst;
using llvm::CastInst;
using llvm::ConstantInt;
using llvm::DataLayout;
using llvm::DebugLoc;
using llvm::dyn_cast;
using llvm::GetElementPtrInst;
using llvm::GlobalVariable;
using llvm::Instruction;
using llvm::IRBuilder;
using llvm::LoadInst;
using llvm::Module;
using llvm::StoreInst;
using llvm::StructType;
using llvm::Twine;
using llvm::Type;
using llvm::Value;

// std::string infoFile = "witnessInfo";
// std::string echoCommand = "echo";
// TODO(hbgit): Work with other types
// FIX: It it not current function

/**
  void MemoryTrackPass::addWitnessInfo(std::string info) {
// int result = system(info.c_str());
// If result != 0 means that something gone wrong
}**/

namespace {
inline Instruction *BBIteratorToInst(BasicBlock::iterator i) {
  Instruction *pointer = reinterpret_cast<Instruction *>(&*i);
  return pointer;
}
}  // namespace

// TODO(hbgit): make dynCast only one time
void MemoryTrackPass::instrumentPointer() {
  StoreInst *storeInst = dyn_cast<StoreInst>(&*this->currentInstruction);
  Value *var_address = storeInst->getPointerOperand();
  Value *receives = storeInst->getValueOperand();

  auto j = this->currentInstruction;

  Twine bitcast("bitcast");

  Value *varPointerCast =
      CastInst::CreatePointerCast(var_address, PointerType::get(*this->Ctx, 0),
                                  bitcast, BBIteratorToInst(j));

  Value *receivesPointerCast = CastInst::CreatePointerCast(
      receives, PointerType::get(*this->Ctx, 0), bitcast, BBIteratorToInst(j));

  ++j;

  IRBuilder<> builder(BBIteratorToInst(j));
  Value *name_llvm = builder.CreateGlobalStringPtr(var_address->getName());

  Value *function_llvm =
      builder.CreateGlobalStringPtr(currentFunction->getName());

  Value *args[] = {varPointerCast, receivesPointerCast, this->scope_value,
                   name_llvm,      this->line_value,    function_llvm};

  builder.CreateCall(this->map2check_pointer, args);
}

/** Widens or narrows a size operand to the type the runtime call declares.
 *
 * The allocation size is taken straight from the program's own call, and its
 * type is whatever that program declared. The runtime helpers are registered
 * with an i64 size, so any program allocating with a narrower integer produced
 * a call whose argument type did not match its signature -- and LLVM rejects
 * the module outright:
 *
 *   Call parameter type does not match function signature!
 *   LLVM ERROR: Broken module found, compilation aborted!
 *
 * Not a corner case. On the Test-Comp corpus this killed all 110 ProductLines
 * tasks, two seconds into a sixty-second budget, plus a share of ECA -- the
 * CIL-processed sources there allocate with i32. It went unseen because the
 * Juliet and CASTLE programs allocate with i64, so every benchmark this tool
 * is regularly run against happened to match. */
static Value *coerceToParamType(IRBuilder<> &builder, Value *value,
                                FunctionCallee callee, unsigned argIndex) {
  Type *wanted = callee.getFunctionType()->getParamType(argIndex);
  if (value->getType() == wanted) return value;
  if (value->getType()->isIntegerTy() && wanted->isIntegerTy()) {
    // Signed: an allocation size is non-negative in practice, but a program is
    // free to compute one in a signed type, and truncating a sign-extended
    // value back is what preserves it either way.
    return builder.CreateSExtOrTrunc(value, wanted);
  }
  return value;
}

void MemoryTrackPass::instrumentPosixMemAllign() {
  CallInst *callInst = dyn_cast<CallInst>(&*this->currentInstruction);

  this->calleeFunction = callInst->getCalledFunction();

  auto j = this->currentInstruction;
  ++j;

  // Adds map2check_malloc with allocated address and size
  IRBuilder<> builder(BBIteratorToInst(j));
  auto size = callInst->getArgOperand(2);
  auto pointer = callInst->getOperand(0);

  Twine bitcast("bitcast");

  Value *varPointerCast = CastInst::CreatePointerCast(
      pointer, PointerType::get(*this->Ctx, 0), bitcast, BBIteratorToInst(j));

  Value *args[] = {varPointerCast,
                   coerceToParamType(builder, size, map2check_posix, 1)};
  builder.CreateCall(map2check_posix, args);
}

// TODO(hbgit): make dynCast only one time
void MemoryTrackPass::instrumentMalloc() {
  CallInst *callInst = dyn_cast<CallInst>(&*this->currentInstruction);
  auto j = this->currentInstruction;
  ++j;

  // Adds map2check_malloc with allocated address and size
  IRBuilder<> builder(BBIteratorToInst(j));
  Value *size = callInst->getArgOperand(0);
  Twine bitcast("bitcast");
  // if (size == NULL) {
  // }
  Value *args[] = {callInst,
                   coerceToParamType(builder, size, map2check_malloc, 1)};
  builder.CreateCall(map2check_malloc, args);
}

void MemoryTrackPass::instrumentRealloc() {
  CallInst *callInst = dyn_cast<CallInst>(&*this->currentInstruction);
  auto j = this->currentInstruction;
  IRBuilder<> freeBuilder(BBIteratorToInst(j));
  auto function_name = this->currentFunction->getName();
  Value *function_llvm = freeBuilder.CreateGlobalStringPtr(function_name);

  Value *nullValid = ConstantInt::getSigned(Type::getInt1Ty(*this->Ctx), 1);

  Value *freeArgs[] = {callInst->getArgOperand(0), this->line_value,
                       function_llvm, nullValid};

  freeBuilder.CreateCall(map2check_free_resolved_address, freeArgs);

  ++j;

  // Adds map2check_malloc with allocated address and size
  IRBuilder<> builder(BBIteratorToInst(j));
  auto size = callInst->getArgOperand(1);
  Value *args[] = {callInst,
                   coerceToParamType(builder, size, map2check_malloc, 1)};
  builder.CreateCall(map2check_malloc, args);
}

// BUG on map2check_load
void MemoryTrackPass::instrumentMemset() {
  CallInst *callInst = dyn_cast<CallInst>(&*this->currentInstruction);
  auto j = this->currentInstruction;

  auto function_name = this->currentFunction->getName();

  auto size = callInst->getArgOperand(2);
  auto pointer = callInst->getOperand(0);

  Twine bitcast("bitcast");

  Value *varPointerCast = CastInst::CreatePointerCast(
      pointer, PointerType::get(*this->Ctx, 0), bitcast, BBIteratorToInst(j));

  IRBuilder<> builder(BBIteratorToInst(j));
  Value *function_llvm = builder.CreateGlobalStringPtr(function_name);

  // map2check_load takes an i64 size; the intrinsic's may be i32.
  Value *sizeCast = CastInst::CreateIntegerCast(
      size, Type::getInt64Ty(*this->Ctx), false, bitcast, BBIteratorToInst(j));
  Value *args[] = {varPointerCast, sizeCast};
  builder.CreateCall(map2check_load, args);

  Value *args2[] = {this->line_value, function_llvm};
  builder.CreateCall(map2check_check_deref, args2);
}

void MemoryTrackPass::instrumentMemcpy() {
  CallInst *callInst = dyn_cast<CallInst>(&*this->currentInstruction);
  auto j = this->currentInstruction;

  auto function_name = this->currentFunction->getName();

  auto size = callInst->getArgOperand(2);
  auto pointer_destiny = callInst->getOperand(0);
  auto pointer_origin = callInst->getArgOperand(1);

  Twine bitcast("bitcast_memcpy");

  Value *varPointerCast = CastInst::CreatePointerCast(
      pointer_destiny, PointerType::get(*this->Ctx, 0), bitcast,
      BBIteratorToInst(j));

  Value *sizeCast = CastInst::CreateIntegerCast(
      size, Type::getInt64Ty(*this->Ctx), true, bitcast, BBIteratorToInst(j));

  Value *varPointerCastOrigin = CastInst::CreatePointerCast(
      pointer_origin, PointerType::get(*this->Ctx, 0), bitcast,
      BBIteratorToInst(j));

  IRBuilder<> builder(BBIteratorToInst(j));
  Value *function_llvm = builder.CreateGlobalStringPtr(function_name);

  Value *args2[] = {varPointerCastOrigin, sizeCast};
  builder.CreateCall(map2check_load, args2);

  Value *args3[] = {this->line_value, function_llvm};
  // builder.CreateCall(map2check_check_deref, args3);

  Value *args[] = {varPointerCast, sizeCast};
  builder.CreateCall(map2check_load, args);
  builder.CreateCall(map2check_load, args2);
  builder.CreateCall(map2check_check_deref, args3);
}

namespace {
/** Behind MAP2CHECK_CHECK_CSTRINGS=1 until measured on more of Juliet. The
 * check fixes a wrong TRUE (CWE193 "cpy" bad: the buffer is full, the read
 * always overruns it) and makes a wrong FALSE on the matching good tasks, whose
 * terminator is a byte never initialized -- which SV-COMP counts as a
 * terminator and a native or KLEE run does not (R21: one of each in 50). */
bool cstringChecksEnabled() {
  const char *knob = std::getenv("MAP2CHECK_CHECK_CSTRINGS");
  return knob != nullptr && std::string(knob) == "1";
}

/** The argument positions a constant printf format reads as strings: each
 * %s without a precision (a %.Ns may legitimately point at an unterminated
 * buffer). `first` is the position of the first variadic argument. Returns
 * nothing for a format it cannot follow (%n$ positional arguments). */
std::vector<unsigned> stringArgumentsOf(llvm::StringRef format,
                                        unsigned first) {
  std::vector<unsigned> positions;
  unsigned argument = first;
  for (size_t i = 0; i < format.size(); ++i) {
    if (format[i] != '%') continue;
    ++i;
    if (i < format.size() && format[i] == '%') continue;
    // flags
    while (i < format.size() && llvm::StringRef("-+ #0'").contains(format[i]))
      ++i;
    // width
    if (i < format.size() && format[i] == '*') {
      ++argument;
      ++i;
    }
    while (i < format.size() && isdigit(static_cast<unsigned char>(format[i])))
      ++i;
    if (i < format.size() && format[i] == '$') return {};
    // precision
    bool precision = false;
    if (i < format.size() && format[i] == '.') {
      precision = true;
      ++i;
      if (i < format.size() && format[i] == '*') {
        ++argument;
        ++i;
      }
      while (i < format.size() &&
             isdigit(static_cast<unsigned char>(format[i])))
        ++i;
    }
    // length modifiers
    bool wide = false;
    while (i < format.size() && llvm::StringRef("hlLqjzt").contains(format[i])) {
      if (format[i] == 'l') wide = true;
      ++i;
    }
    if (i >= format.size()) break;
    // GNU %m prints strerror(errno) and consumes no argument; the * of its
    // width or precision, counted above, still does.
    if (format[i] == 'm') continue;
    if (format[i] == 's' && !precision && !wide) positions.push_back(argument);
    ++argument;
  }
  return positions;
}
}  // namespace

/* KLEE's uClibc declares printf without defining it, so KLEE runs it as a
 * native external call: whatever it reads is read outside every check. An
 * unterminated buffer printed with %s -- Juliet's CWE121 CWE193 "cpy" tasks --
 * came back TRUE. The strings the call will read are checked here, before it:
 * the format's %s arguments when the format is a constant, the first argument
 * of puts/fputs. */
void MemoryTrackPass::instrumentCStringArguments() {
  CallInst *callInst = dyn_cast<CallInst>(&*this->currentInstruction);
  llvm::StringRef name = this->calleeFunction->getName();

  std::vector<unsigned> strings;
  if (name == "puts" || name == "fputs") {
    strings.push_back(0);
  } else {
    const unsigned formatIndex =
        name == "printf" ? 0 : (name == "snprintf" ? 2 : 1);
    if (callInst->arg_size() <= formatIndex) return;
    llvm::StringRef format;
    if (!llvm::getConstantStringInfo(callInst->getArgOperand(formatIndex),
                                     format)) {
      return;
    }
    strings = stringArgumentsOf(format, formatIndex + 1);
  }
  if (strings.empty()) return;

  IRBuilder<> builder(&*this->currentInstruction);
  Value *function_llvm =
      builder.CreateGlobalStringPtr(this->currentFunction->getName());
  for (unsigned position : strings) {
    if (position >= callInst->arg_size()) continue;
    Value *argument = callInst->getArgOperand(position);
    if (!argument->getType()->isPointerTy()) continue;
    builder.CreateCall(map2check_check_cstring, {argument});
  }
  Value *args[] = {this->line_value, function_llvm};
  builder.CreateCall(map2check_check_deref, args);
}

void MemoryTrackPass::instrumentAlloca() {
  CallInst *callInst = dyn_cast<CallInst>(&*this->currentInstruction);
  auto j = this->currentInstruction;
  ++j;

  // Adds map2check_malloc with allocated address and size
  IRBuilder<> builder(BBIteratorToInst(j));
  auto size = callInst->getArgOperand(0);

  Twine non_det("bitcast_map2check_alloca");
  Value *pointerCast = CastInst::CreatePointerCast(
      callInst, PointerType::get(*this->Ctx, 0), non_det, BBIteratorToInst(j));

  auto function_name = "";
  Value *function_llvm = builder.CreateGlobalStringPtr(function_name);

  Value *args[] = {function_llvm, pointerCast,      size,
                   size,          this->line_value, this->scope_value};

  builder.CreateCall(map2check_alloca, args);
}

/* For the purpose of memory checking calloc is basically
 * a malloc with 2 args, the first is how many elements
 * and the second is the size of the primitive element
 */
void MemoryTrackPass::instrumentCalloc() {
  CallInst *callInst = dyn_cast<CallInst>(&*this->currentInstruction);
  auto j = this->currentInstruction;
  ++j;

  IRBuilder<> builder(BBIteratorToInst(j));
  auto quantityOfElements = callInst->getArgOperand(0);
  auto sizeOfElements = callInst->getArgOperand(1);
  Value *args[] = {callInst, quantityOfElements, sizeOfElements};
  builder.CreateCall(map2check_calloc, args);
}

// TODO(hbgit): make dynCast only one time
void MemoryTrackPass::instrumentFree() {
  CallInst *callInst = dyn_cast<CallInst>(&*this->currentInstruction);
  auto j = this->currentInstruction;
  // ++j;

  this->calleeFunction = callInst->getCalledFunction();
  this->getDebugInfo();
  LoadInst *li;
  IRBuilder<> builder(BBIteratorToInst(j));

  auto function_name = this->currentFunction->getName();
  Value *function_llvm = builder.CreateGlobalStringPtr(function_name);

  if (this->calleeFunction == NULL) {
    Value *v = callInst->getCalledOperand();
    this->calleeFunction = dyn_cast<Function>(v->stripPointerCasts());
    li = dyn_cast<LoadInst>(callInst->getArgOperand(0));

  } else {
    // Value* addr = callInst->getArgOperand(0)->stripPointerCasts();

    li = dyn_cast<LoadInst>(callInst->getArgOperand(0)->stripPointerCasts());
  }
  if (li == NULL) {
    Value *nullNotValid =
        ConstantInt::getSigned(Type::getInt1Ty(*this->Ctx), 0);

    Value *args[] = {callInst->getArgOperand(0), this->line_value,
                     function_llvm, nullNotValid};

    builder.CreateCall(map2check_free_resolved_address, args);
  } else {
    auto name = li->getPointerOperand()->getName();
    Value *name_llvm = builder.CreateGlobalStringPtr(name);

    Twine non_det("bitcast_map2check");
    Value *pointerCast = CastInst::CreatePointerCast(
        li->getPointerOperand(), PointerType::get(*this->Ctx, 0), non_det,
        BBIteratorToInst(j));

    Value *args[] = {
        name_llvm,        pointerCast,   this->scope_value,
        this->line_value, function_llvm,
    };

    builder.CreateCall(map2check_free, args);
  }
}

void MemoryTrackPass::getDebugInfo() {
  unsigned scope_number;
  unsigned line_number;
  DebugLoc location = this->currentInstruction->getDebugLoc();
  if (location) {
    scope_number = location.getScope()->getMetadataID();
    line_number = location.getLine();

  } else {
    scope_number = 0;
    line_number = 0;
  }

  this->scope_value =
      ConstantInt::getSigned(Type::getInt64Ty(*this->Ctx), scope_number);
  this->line_value =
      ConstantInt::getSigned(Type::getInt64Ty(*this->Ctx), line_number);
}

int MemoryTrackPass::getLineNumber() {
  unsigned line_number;
  DebugLoc location = this->currentInstruction->getDebugLoc();
  if (location) {
    line_number = location.getLine();
  } else {
    line_number = 0;
  }
  return line_number;
}

void MemoryTrackPass::instrumentInit() {
  Function::iterator bb = this->currentFunction->begin();
  BasicBlock::iterator i = bb->begin();

  IRBuilder<> builder(BBIteratorToInst(i));
  Module *currentModule = this->currentFunction->getParent();

  std::vector<GlobalVariable *> globals;
  for (auto globalVar = currentModule->global_begin();
       globalVar != currentModule->global_end(); globalVar++) {
    GlobalVariable *variable = dyn_cast<GlobalVariable>(&*globalVar);
    globals.push_back(variable);
  }

  for (unsigned pos = 0; pos < globals.size(); pos++) {
    GlobalVariable *variable = globals[pos];
    // errs () << "VAR: " << variable->getName() << "\n";
    const DataLayout dataLayout = currentModule->getDataLayout();
    auto type = variable->getValueType();
    unsigned typeSize = dataLayout.getTypeSizeInBits(type) / 8;
    unsigned primitiveSize = 0;

    if (type->isArrayTy()) {
      type = type->getArrayElementType();
    }

    if (type->isVectorTy()) {
      type = type->getScalarType();
    }

    primitiveSize = dataLayout.getTypeSizeInBits(type) / 8;

    Value *name_llvm = builder.CreateGlobalStringPtr(variable->getName());

    ConstantInt *typeSizeValue =
        ConstantInt::getSigned(Type::getInt64Ty(*this->Ctx), typeSize);
    ConstantInt *primitiveSizeValue =
        ConstantInt::getSigned(Type::getInt64Ty(*this->Ctx), primitiveSize);

    Twine non_det("bitcast_map2check");
    Value *pointerCast = CastInst::CreatePointerCast(
        variable, PointerType::get(*this->Ctx, 0), non_det, BBIteratorToInst(i));

    // TODO(hbgit):
    this->currentInstruction = i;
    this->getDebugInfo();
    /**
      errs() << *name_llvm << " (1) \n";
      errs() << *pointerCast << " (2) \n";
      errs() << *typeSizeValue << " (3) \n";
      errs() << *primitiveSizeValue << " (4) \n";
      errs() << *this->line_value << " (5) \n";
      errs() << *this->scope_value << " (6) \n";
      errs() << "----------------- \n";
     **/

    // const char* name, void* ptr, int size, int size_of_primitive, int line,
    // int scope)
    Value *args[] = {name_llvm,          pointerCast,      typeSizeValue,
                     primitiveSizeValue, this->line_value, this->scope_value};
    builder.CreateCall(map2check_alloca, args);
  }
}

void MemoryTrackPass::switchCallInstruction() {
  llvm::StringRef calleeName = this->calleeFunction->getName();

  // TODO(hbgit): Resolve SVCOMP ISSUE
  if (this->calleeFunction->getName() == "free") {
    this->instrumentFree();
  } else if (this->calleeFunction->getName() == "cfree") {
    this->instrumentFree();
  } else if (this->calleeFunction->getName() == "posix_memalign") {
    this->instrumentPosixMemAllign();
  } else if (llvm::isa<llvm::MemSetInst>(&*this->currentInstruction) ||
             calleeName == "memset") {
    // By the intrinsic's kind, not its name. The names carried the pointer
    // types -- llvm.memset.p0i8.i64 -- and with opaque pointers LLVM 16 names
    // them llvm.memset.p0.i64: matched by name, no memset, memcpy or memmove
    // clang emitted was checked at all (memset(p, 0, 16) on 8 malloc'd bytes
    // came back UNKNOWN, found only by KLEE's own bounds check).
    this->instrumentMemset();
  } else if (llvm::isa<llvm::MemTransferInst>(&*this->currentInstruction) ||
             calleeName == "memcpy" || calleeName == "memmove") {
    this->instrumentMemcpy();
  } else if ((calleeName == "printf" || calleeName == "fprintf" ||
              calleeName == "sprintf" || calleeName == "snprintf" ||
              calleeName == "puts" || calleeName == "fputs") &&
             cstringChecksEnabled()) {
    this->instrumentCStringArguments();
  } else if (this->calleeFunction->getName() == "malloc") {
    this->instrumentMalloc();
  } else if (this->calleeFunction->getName() == "valloc") {
    this->instrumentMalloc();
  } else if (this->calleeFunction->getName() == "alloca") {
    this->instrumentAlloca();
  } else if (this->calleeFunction->getName() == "calloc") {
    this->instrumentCalloc();
  } else if (this->calleeFunction->getName() == "realloc") {
    this->instrumentRealloc();
  }
}

void MemoryTrackPass::instrumentFunctionAddress() {
  if (!this->mainFunctionInitialized) {
    this->functionsValues.push_back(this->currentFunction);
    return;
  }

  Function::iterator bb = this->mainFunction->begin();
  // // bb--;

  BasicBlock::iterator i = bb->begin();
  i++;

  IRBuilder<> builder(BBIteratorToInst(i));
  for (unsigned iterator = 0; iterator < this->functionsValues.size();
       iterator++) {
    Value *name_llvm = builder.CreateGlobalStringPtr(
        this->functionsValues[iterator]->getName());

    Twine non_det("bitcast_map2check");
    Value *pointerCast = CastInst::CreatePointerCast(
        this->functionsValues[iterator], PointerType::get(*this->Ctx, 0),
        non_det, BBIteratorToInst(i));

    Value *instrumentationArgs[] = {name_llvm, pointerCast};
    builder.CreateCall(map2check_function, instrumentationArgs);
  }

  this->functionsValues.clear();
}

void MemoryTrackPass::instrumentAllocation() {
  AllocaInst *allocaInst = dyn_cast<AllocaInst>(&*this->currentInstruction);

  auto j = this->currentInstruction;
  j++;

  Module *M = this->currentFunction->getParent();
  const DataLayout dataLayout = M->getDataLayout();

  auto type = allocaInst->getAllocatedType();

  unsigned typeSize = dataLayout.getTypeSizeInBits(type) / 8;

  unsigned primitiveSize = 0;

  if (type->isArrayTy()) {
    type = type->getArrayElementType();
  }

  if (type->isVectorTy()) {
    type = type->getScalarType();
  }

  primitiveSize = dataLayout.getTypeSizeInBits(type) / 8;
  IRBuilder<> builder(BBIteratorToInst(j));
  Value *name_llvm = builder.CreateGlobalStringPtr(allocaInst->getName());

  ConstantInt *typeSizeValue =
      ConstantInt::getSigned(Type::getInt64Ty(*this->Ctx), typeSize);
  ConstantInt *primitiveSizeValue =
      ConstantInt::getSigned(Type::getInt64Ty(*this->Ctx), primitiveSize);

  Twine non_det("bitcast_map2check");
  Value *pointerCast = CastInst::CreatePointerCast(
      allocaInst, PointerType::get(*this->Ctx, 0), non_det, BBIteratorToInst(j));

  Value *args[] = {name_llvm,          pointerCast,      typeSizeValue,
                   primitiveSizeValue, this->line_value, this->scope_value};
  builder.CreateCall(map2check_alloca, args);
}

// TODO(hbgit): make dynCast only one time
void MemoryTrackPass::runOnCallInstruction() {
  CallInst *callInst = dyn_cast<CallInst>(&*this->currentInstruction);

  this->calleeFunction = callInst->getCalledFunction();

  if (this->calleeFunction == NULL) {
    Value *v = callInst->getCalledOperand();
    this->calleeFunction = dyn_cast<Function>(v->stripPointerCasts());

    if (this->calleeFunction != NULL) {
      this->switchCallInstruction();
    }
  } else {
    this->switchCallInstruction();
  }

  this->calleeFunction = NULL;
}

// TODO(hbgit): make dynCast only one time
void MemoryTrackPass::runOnStoreInstruction() {
  StoreInst *storeInst = dyn_cast<StoreInst>(&*this->currentInstruction);
  if (storeInst->getValueOperand()->getType()->isPointerTy()) {
    this->instrumentPointer();
  }

  Value *var_address = storeInst->getPointerOperand();
  Value *receives = storeInst->getValueOperand();

  Module *M = this->currentFunction->getParent();
  const DataLayout dataLayout = M->getDataLayout();

  auto type = receives->getType();
  unsigned typeSize = dataLayout.getTypeSizeInBits(type) / 8;
  ConstantInt *typeSizeValue =
      ConstantInt::getSigned(Type::getInt64Ty(*this->Ctx), typeSize);

  auto j = this->currentInstruction;
  //    j--;

  Twine non_det("bitcast_map2check_store");
  Value *pointerCast =
      CastInst::CreatePointerCast(var_address, PointerType::get(*this->Ctx, 0),
                                  non_det, BBIteratorToInst(j));
  //    j++;
  IRBuilder<> builder(BBIteratorToInst(j));
  Value *args[] = {pointerCast, typeSizeValue};
  builder.CreateCall(map2check_load, args);

  Value *function_name_llvm =
      builder.CreateGlobalStringPtr(this->currentFunction->getName());
  Value *args2[] = {this->line_value, function_name_llvm};
  builder.CreateCall(map2check_check_deref, args2);
}

void MemoryTrackPass::instrumentNotStaticArrayAlloca() {
  AllocaInst *allocaInst = dyn_cast<AllocaInst>(&*this->currentInstruction);
  Value *v = allocaInst->getArraySize();
  //    Value* v = allocaInst->getOperand(0);

  auto j = this->currentInstruction;
  j++;

  Module *M = this->currentFunction->getParent();
  const DataLayout dataLayout = M->getDataLayout();

  auto type = allocaInst->getAllocatedType();
  unsigned primitiveSize = 0;
  //    type->get

  primitiveSize = dataLayout.getTypeSizeInBits(type) / 8;
  IRBuilder<> builder(BBIteratorToInst(j));
  Value *name_llvm = builder.CreateGlobalStringPtr(allocaInst->getName());

  ConstantInt *primitiveSizeValue =
      ConstantInt::getSigned(Type::getInt64Ty(*this->Ctx), primitiveSize);

  Twine non_det("bitcast_map2check");
  Value *pointerCast = CastInst::CreatePointerCast(
      allocaInst, PointerType::get(*this->Ctx, 0), non_det, BBIteratorToInst(j));

  Value *sizeCast = CastInst::CreateIntegerCast(
      v, Type::getInt64Ty(*this->Ctx), true, non_det, BBIteratorToInst(j));

  Value *args[] = {name_llvm,          pointerCast,      sizeCast,
                   primitiveSizeValue, this->line_value, this->scope_value};
  builder.CreateCall(map2check_non_static_alloca, args);
}

void MemoryTrackPass::instrumentArrayAlloca() {
  AllocaInst *allocaInst = dyn_cast<AllocaInst>(&*this->currentInstruction);
  Value *v = allocaInst->getArraySize();
  //    Value* v = allocaInst->getOperand(0);

  auto j = this->currentInstruction;
  j++;

  Module *M = this->currentFunction->getParent();
  const DataLayout dataLayout = M->getDataLayout();

  auto type = v->getType();
  unsigned primitiveSize = 0;

  primitiveSize = dataLayout.getTypeSizeInBits(type) / 8;
  IRBuilder<> builder(BBIteratorToInst(j));
  Value *name_llvm = builder.CreateGlobalStringPtr(allocaInst->getName());

  ConstantInt *primitiveSizeValue =
      ConstantInt::getSigned(Type::getInt64Ty(*this->Ctx), primitiveSize);

  Twine non_det("bitcast_map2check");
  Value *pointerCast = CastInst::CreatePointerCast(
      allocaInst, PointerType::get(*this->Ctx, 0), non_det, BBIteratorToInst(j));

  Value *sizeCast = CastInst::CreateIntegerCast(
      v, Type::getInt64Ty(*this->Ctx), true, non_det, BBIteratorToInst(j));

  Value *args[] = {name_llvm,          pointerCast,      sizeCast,
                   primitiveSizeValue, this->line_value, this->scope_value};
  builder.CreateCall(map2check_alloca, args);
}

void MemoryTrackPass::runOnAllocaInstruction() {
  AllocaInst *allocaInst = dyn_cast<AllocaInst>(&*this->currentInstruction);

  if (allocaInst->isArrayAllocation()) {
    if (allocaInst->isStaticAlloca()) {
      this->instrumentArrayAlloca();
    } else {
      this->instrumentNotStaticArrayAlloca();
    }

  } else {
    this->instrumentAllocation();
  }
}

void MemoryTrackPass::runOnLoadInstruction() {
  LoadInst *loadInst = dyn_cast<LoadInst>(&*this->currentInstruction);

  Value *v = loadInst->getPointerOperand()->stripPointerCasts();

  Module *M = this->currentFunction->getParent();
  const DataLayout dataLayout = M->getDataLayout();

  auto type = loadInst->getType();
  unsigned typeSize = dataLayout.getTypeSizeInBits(type) / 8;
  ConstantInt *typeSizeValue =
      ConstantInt::getSigned(Type::getInt64Ty(*this->Ctx), typeSize);

  auto j = this->currentInstruction;
  //    j--;

  Twine non_det("bitcast_map2check");
  Value *pointerCast = CastInst::CreatePointerCast(
      v, PointerType::get(*this->Ctx, 0), non_det, BBIteratorToInst(j));
  //    j++;
  IRBuilder<> builder(BBIteratorToInst(j));
  Value *args[] = {pointerCast, typeSizeValue};
  builder.CreateCall(map2check_load, args);

  Value *function_name_llvm =
      builder.CreateGlobalStringPtr(this->currentFunction->getName());
  Value *args2[] = {this->line_value, function_name_llvm};
  builder.CreateCall(map2check_check_deref, args2);
}

void MemoryTrackPass::prepareMap2CheckInstructions() {
  Function &F = *this->currentFunction;

  this->map2check_load = F.getParent()->getOrInsertFunction(
      "map2check_load", Type::getVoidTy(*this->Ctx),
      PointerType::get(*this->Ctx, 0), Type::getInt64Ty(*this->Ctx));

  this->map2check_free_resolved_address = F.getParent()->getOrInsertFunction(
      "map2check_free_resolved_address", Type::getVoidTy(*this->Ctx),
      PointerType::get(*this->Ctx, 0), Type::getInt64Ty(*this->Ctx),
      PointerType::get(*this->Ctx, 0), Type::getInt1Ty(*this->Ctx));

  this->map2check_pointer = F.getParent()->getOrInsertFunction(
      "map2check_add_store_pointer", Type::getVoidTy(*this->Ctx),
      PointerType::get(*this->Ctx, 0), PointerType::get(*this->Ctx, 0),
      Type::getInt64Ty(*this->Ctx), PointerType::get(*this->Ctx, 0),
      Type::getInt64Ty(*this->Ctx), PointerType::get(*this->Ctx, 0));

  this->map2check_check_cstring = F.getParent()->getOrInsertFunction(
      "map2check_check_cstring", Type::getVoidTy(*this->Ctx),
      PointerType::get(*this->Ctx, 0));

  this->map2check_check_deref = F.getParent()->getOrInsertFunction(
      "map2check_check_deref", Type::getVoidTy(*this->Ctx),
      Type::getInt64Ty(*this->Ctx), PointerType::get(*this->Ctx, 0));

  this->map2check_malloc = F.getParent()->getOrInsertFunction(
      "map2check_malloc", Type::getVoidTy(*this->Ctx),
      PointerType::get(*this->Ctx, 0), Type::getInt64Ty(*this->Ctx));

  this->map2check_posix = F.getParent()->getOrInsertFunction(
      "map2check_posix", Type::getVoidTy(*this->Ctx),
      PointerType::get(*this->Ctx, 0), Type::getInt64Ty(*this->Ctx));

  this->map2check_calloc = F.getParent()->getOrInsertFunction(
      "map2check_calloc", Type::getVoidTy(*this->Ctx),
      PointerType::get(*this->Ctx, 0), Type::getInt64Ty(*this->Ctx),
      Type::getInt64Ty(*this->Ctx));

  this->map2check_alloca = F.getParent()->getOrInsertFunction(
      "map2check_alloca", Type::getVoidTy(*this->Ctx),
      PointerType::get(*this->Ctx, 0), PointerType::get(*this->Ctx, 0),
      Type::getInt64Ty(*this->Ctx), Type::getInt64Ty(*this->Ctx),
      Type::getInt64Ty(*this->Ctx), Type::getInt64Ty(*this->Ctx));

  this->map2check_non_static_alloca = F.getParent()->getOrInsertFunction(
      "map2check_non_static_alloca", Type::getVoidTy(*this->Ctx),
      PointerType::get(*this->Ctx, 0), PointerType::get(*this->Ctx, 0),
      Type::getInt64Ty(*this->Ctx), Type::getInt64Ty(*this->Ctx),
      Type::getInt64Ty(*this->Ctx), Type::getInt64Ty(*this->Ctx));

  this->map2check_function = F.getParent()->getOrInsertFunction(
      "map2check_function", Type::getVoidTy(*this->Ctx),
      PointerType::get(*this->Ctx, 0), PointerType::get(*this->Ctx, 0));

  this->map2check_free = F.getParent()->getOrInsertFunction(
      "map2check_free", Type::getVoidTy(*this->Ctx),
      PointerType::get(*this->Ctx, 0), PointerType::get(*this->Ctx, 0),
      Type::getInt64Ty(*this->Ctx), Type::getInt64Ty(*this->Ctx),
      PointerType::get(*this->Ctx, 0));

  if (WasmModeActive) {
    Type *i32 = Type::getInt32Ty(*this->Ctx);
    Type *i64 = Type::getInt64Ty(*this->Ctx);
    this->map2check_wasm_alloc_enter = F.getParent()->getOrInsertFunction(
        "map2check_wasm_alloc_enter", Type::getVoidTy(*this->Ctx), i32, i64);

    this->map2check_wasm_alloc_leave = F.getParent()->getOrInsertFunction(
        "map2check_wasm_alloc_leave", Type::getVoidTy(*this->Ctx), i32, i64,
        i64, i64);

    this->map2check_wasm_check_access = F.getParent()->getOrInsertFunction(
        "map2check_wasm_check_access", Type::getVoidTy(*this->Ctx),
        Type::getInt64Ty(*this->Ctx), Type::getInt64Ty(*this->Ctx),
        Type::getInt32Ty(*this->Ctx));

    this->map2check_wasm_enter_function = F.getParent()->getOrInsertFunction(
        "map2check_wasm_enter_function", Type::getVoidTy(*this->Ctx),
        PointerType::get(*this->Ctx, 0));

    this->map2check_wasm_leave_function = F.getParent()->getOrInsertFunction(
        "map2check_wasm_leave_function", Type::getVoidTy(*this->Ctx));
  }
}

void MemoryTrackPass::instrumentFunctionArgumentAddress() {
  Function *F = this->currentFunction;
  Module *M = this->currentFunction->getParent();
  const DataLayout dataLayout = M->getDataLayout();

  Function::iterator bb = this->currentFunction->begin();
  // // bb--;

  BasicBlock::iterator i = bb->begin();
  i++;
  //    i++;

  for (auto arg = F->arg_begin(); arg != F->arg_end(); arg++) {
    Argument *functionArg = &(*arg);

    //        functionArg->
    auto type = functionArg->getType();
    unsigned typeSize = dataLayout.getTypeSizeInBits(type) / 8;
    IRBuilder<> builder(BBIteratorToInst(i));
    Value *name_llvm = builder.CreateGlobalStringPtr(functionArg->getName());

    ConstantInt *typeSizeValue =
        ConstantInt::getSigned(Type::getInt64Ty(*this->Ctx), typeSize);
    Value *argCast;

    if (type->isPointerTy()) {
      Twine mapcheck_bitcast_argument("mapcheck_bitcast_argument");
      argCast = CastInst::CreatePointerCast(
          functionArg, PointerType::get(*this->Ctx, 0),
          mapcheck_bitcast_argument, BBIteratorToInst(i));

    } else {
      argCast = functionArg;
    }

    //        ConstantInt* primitiveSizeValue =
    //        ConstantInt::getSigned(Type::getInt64Ty(*this->Ctx),
    //        primitiveSize);

    Value *args[] = {name_llvm,     argCast,          typeSizeValue,
                     typeSizeValue, this->line_value, this->scope_value};
    builder.CreateCall(map2check_alloca, args);
  }
}

PreservedAnalyses MemoryTrackPass::run(Function &F,
                                       llvm::FunctionAnalysisManager &AM) {
  this->Ctx = &F.getContext();
  this->currentFunction = &F;
  this->prepareMap2CheckInstructions();
  // this->instrumentInit(); //overhead BUG

  // A lifted module's own memory is its linear memory, and that is all
  // --wasm checks. The native pointers in wasm2c's code (the instance, the
  // memory's data buffer the runtime callocs, va_lists) belong to the
  // runtime: tracked natively, every access to the linear memory was a
  // dereference of an untracked block (FALSE-DEREF in load_data, on every
  // module).
  if (WasmModeActive) {
    this->instrumentWasmMemory(F);
    return PreservedAnalyses::none();
  }

  if (F.getName() == MemTrackEntryFunction) {
    this->functionsValues.push_back(this->currentFunction);
    this->mainFunctionInitialized = true;
    this->mainFunction = &F;
    this->instrumentInit();
  }

  for (Function::iterator bb = F.begin(), e = F.end(); bb != e; ++bb) {
    for (BasicBlock::iterator i = bb->begin(), e = bb->end(); i != e; ++i) {
      this->currentInstruction = i;

      if (dyn_cast<CallInst>(&*i) != NULL) {
        this->getDebugInfo();
        this->runOnCallInstruction();
      } else if (dyn_cast<StoreInst>(&*this->currentInstruction) != NULL) {
        this->getDebugInfo();
        this->runOnStoreInstruction();
      } else if (dyn_cast<AllocaInst>(&*this->currentInstruction) != NULL) {
        this->getDebugInfo();
        this->runOnAllocaInstruction();
      } else if (dyn_cast<LoadInst>(&*this->currentInstruction) != NULL) {
        this->getDebugInfo();
        this->runOnLoadInstruction();
      }
    }
  }

  return PreservedAnalyses::none();
}

namespace {

// The kinds map2check_wasm_alloc_enter/_leave take (WasmRuntimeStubs.c).
enum WasmAllocKind : int32_t {
  kWasmNotAllocator = 0,
  kWasmMalloc = 1,
  kWasmCalloc = 2,
  kWasmRealloc = 3,
  kWasmAligned = 4,
  kWasmFree = 5,
};

// "w2c_<module>_", the prefix wasm2c gives every function of the module,
// read off the one function whose name it always emits:
// wasm2c_<module>_instantiate. Empty if the module was not lifted by wasm2c.
std::string wasmFunctionPrefix(const Module &M) {
  static const std::string head = "wasm2c_", tail = "_instantiate";
  for (const Function &G : M) {
    llvm::StringRef name = G.getName();
    if (name.size() > head.size() + tail.size() && name.startswith(head) &&
        name.endswith(tail)) {
      return "w2c_" +
             name.drop_front(head.size()).drop_back(tail.size()).str() + "_";
    }
  }
  return "";
}

// The allocator a call goes to, by the function's name in the module (the
// wasm name section, which wasi-sdk keeps) and its shape. A module without
// names has no recognisable allocator: its heap is then never checked.
WasmAllocKind wasmAllocKind(const Function &callee, const std::string &prefix) {
  llvm::StringRef name = callee.getName();
  if (prefix.empty() || !name.startswith(prefix)) return kWasmNotAllocator;
  name = name.drop_front(prefix.size());
  const unsigned params = callee.arg_size();
  const bool returnsOffset = callee.getReturnType()->isIntegerTy(32);
  if ((name == "malloc" || name == "dlmalloc") && params == 2 && returnsOffset)
    return kWasmMalloc;
  if ((name == "calloc" || name == "dlcalloc") && params == 3 && returnsOffset)
    return kWasmCalloc;
  if ((name == "realloc" || name == "dlrealloc") && params == 3 &&
      returnsOffset)
    return kWasmRealloc;
  if ((name == "aligned_alloc" || name == "memalign" || name == "dlmemalign") &&
      params == 3 && returnsOffset)
    return kWasmAligned;
  if ((name == "free" || name == "dlfree") && params == 2 &&
      callee.getReturnType()->isVoidTy())
    return kWasmFree;
  return kWasmNotAllocator;
}

// The width in bytes of one of wasm2c's load/store helpers
// (i32_load, i64_store16, f64_load_default32, ...), or 0 if `name` is not
// one. The *_unchecked variants are what the helpers themselves call: they
// are left out so an access is checked once.
uint64_t wasmAccessWidth(llvm::StringRef name) {
  if (name.endswith("_unchecked")) return 0;
  if (name.endswith("_default32")) name = name.drop_back(10);
  if (name.size() < 7 || name[3] != '_') return 0;
  llvm::StringRef type = name.take_front(3);
  if (type != "i32" && type != "i64" && type != "f32" && type != "f64")
    return 0;
  llvm::StringRef op = name.drop_front(4);
  if (op.startswith("load")) {
    op = op.drop_front(4);
  } else if (op.startswith("store")) {
    op = op.drop_front(5);
  } else {
    return 0;
  }
  if (op.empty()) return (type == "i32" || type == "f32") ? 4 : 8;
  if (op.endswith("_s") || op.endswith("_u")) op = op.drop_back(2);
  if (op == "8") return 1;
  if (op == "16") return 2;
  if (op == "32") return 4;
  return 0;
}

// The module's own name for a lifted function: wasm2c writes w2c_<module>_
// followed by the name, with every character outside [A-Za-z0-9_] escaped as
// 0xHH ("__wasi_proc_exit" -> "0x5F_wasi_proc_exit").
std::string wasmSourceName(llvm::StringRef cName, const std::string &prefix) {
  llvm::StringRef mangled = cName.drop_front(prefix.size());
  std::string name;
  for (size_t i = 0; i < mangled.size(); i++) {
    if (mangled[i] == '0' && i + 3 < mangled.size() && mangled[i + 1] == 'x' &&
        llvm::isHexDigit(mangled[i + 2]) && llvm::isHexDigit(mangled[i + 3])) {
      name += static_cast<char>(llvm::hexFromNibbles(mangled[i + 2], mangled[i + 3]));
      i += 3;
    } else {
      name += mangled[i];
    }
  }
  return name;
}

}  // namespace

/* Memory safety of a module lifted by wasm2c.
 *
 * Every access the module makes to its linear memory goes through one of
 * wasm2c's helpers, called with the memory and the offset: i32_load(mem,
 * addr), i64_store8_default32(mem, addr, v), memory_copy(dst, src, d, s, n),
 * memory_fill(mem, d, v, n). The helpers copy with memcpy/memmove/memset, so
 * the accesses are not loads or stores the pass could recognise -- the
 * offset is only visible at the call. Each such call gets a
 * map2check_wasm_check_access(offset, width) before it.
 *
 * Every call to the module's allocator (malloc, calloc, realloc,
 * aligned_alloc, free, and dlmalloc's own names) is bracketed by
 * map2check_wasm_alloc_enter/_leave, which keep the table of blocks the
 * program holds and switch the checks off while the allocator runs. What the
 * runtime makes of them is in WasmRuntimeStubs.c.
 *
 * Until 2026-11 this checked the last index of every GEP feeding a load or a
 * store against the native allocation log. Those were struct fields of
 * wasm2c's instance (field 2 read as "offset 2"), never the linear memory:
 * every module, even `int main(void){return 0;}`, came out FALSE. */
void MemoryTrackPass::instrumentWasmMemory(Function &F) {
  Module *M = F.getParent();
  const std::string prefix = wasmFunctionPrefix(*M);
  Type *i32 = Type::getInt32Ty(*this->Ctx);
  Type *i64 = Type::getInt64Ty(*this->Ctx);

  std::vector<CallInst *> calls;
  for (BasicBlock &block : F) {
    for (Instruction &instruction : block) {
      if (CallInst *call = dyn_cast<CallInst>(&instruction)) {
        if (call->getCalledFunction() != nullptr) calls.push_back(call);
      }
    }
  }

  // A function of the module itself (not one of wasm2c's helpers, nor the
  // generated main): its name goes on the runtime's call stack while it runs,
  // so a violation can say where it happened.
  if (!prefix.empty() && F.getName().startswith(prefix) && !F.empty()) {
    IRBuilder<> entry(&*F.getEntryBlock().getFirstInsertionPt());
    Value *name = entry.CreateGlobalStringPtr(
        wasmSourceName(F.getName(), prefix), "m2c_wasm_fn");
    entry.CreateCall(this->map2check_wasm_enter_function, {name});
    for (BasicBlock &block : F) {
      if (llvm::isa<llvm::ReturnInst>(block.getTerminator())) {
        IRBuilder<> exit(block.getTerminator());
        exit.CreateCall(this->map2check_wasm_leave_function);
      }
    }
  }

  for (CallInst *call : calls) {
    Function *callee = call->getCalledFunction();
    llvm::StringRef name = callee->getName();
    IRBuilder<> before(call);
    auto offset = [&](unsigned arg) {
      return before.CreateZExtOrTrunc(call->getArgOperand(arg), i64);
    };
    auto check = [&](Value *at, Value *width, bool isLoad) {
      before.CreateCall(this->map2check_wasm_check_access,
                        {at, width, ConstantInt::get(i32, isLoad ? 1 : 0)});
    };

    if (uint64_t width = wasmAccessWidth(name)) {
      if (call->arg_size() >= 2 && call->getArgOperand(0)->getType()->isPointerTy())
        check(offset(1), ConstantInt::get(i64, width),
              name.substr(4).startswith("load"));
      continue;
    }
    if (name == "memory_copy" && call->arg_size() == 5) {
      // Both strict: a copy of n bytes reads all n -- the word over-read
      // tolerance is for wasi-libc's word-at-a-time scans, single loads.
      check(offset(2), offset(4), false);
      check(offset(3), offset(4), false);
      continue;
    }
    if (name == "memory_fill" && call->arg_size() == 4) {
      check(offset(1), offset(3), false);
      continue;
    }

    const WasmAllocKind kind = wasmAllocKind(*callee, prefix);
    if (kind == kWasmNotAllocator) continue;
    Value *a0 = offset(1);
    Value *a1 = call->arg_size() >= 3 ? offset(2) : ConstantInt::get(i64, 0);
    Value *kindValue = ConstantInt::get(i32, kind);
    before.CreateCall(this->map2check_wasm_alloc_enter, {kindValue, a0});
    IRBuilder<> after(call->getNextNode());
    Value *ret = kind == kWasmFree
                     ? static_cast<Value *>(ConstantInt::get(i64, 0))
                     : after.CreateZExt(call, i64);
    after.CreateCall(this->map2check_wasm_alloc_leave,
                     {kindValue, ret, a0, a1});
  }
}

// --- New Pass Manager plugin registration ---
extern "C" LLVM_ATTRIBUTE_WEAK ::llvm::PassPluginLibraryInfo
llvmGetPassPluginInfo() {
  return {LLVM_PLUGIN_API_VERSION, "MemoryTrackPass", LLVM_VERSION_STRING,
          [](llvm::PassBuilder& PB) {
            PB.registerPipelineParsingCallback(
                [](llvm::StringRef Name, llvm::FunctionPassManager& FPM,
                   llvm::ArrayRef<llvm::PassBuilder::PipelineElement>) {
                  if (Name == "memory-track") {
                    FPM.addPass(MemoryTrackPass(false, WasmMode.getValue()));
                    return true;
                  }
                  return false;
                });
          }};
}
