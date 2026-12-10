//===--- SemaErrorPropagation.cpp - Error propagation operator 'e??' ------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
//  This file implements semantic analysis for the experimental error
//  propagation operator (-ferror-propagation), see docs/error-propagation.md.
//
//  'e??' is rewritten into a statement expression:
//
//    ({ auto&& __try_value = e;
//       if (!__try_value) return <failure of __try_value>;
//       *fwd(__try_value); })
//
//  where fwd is std::move for an rvalue operand and the identity for an
//  lvalue one (an lvalue operand is never moved from).
//
//  The 'return' is a 'co_return' if the function is a coroutine. A 'co_*'
//  keyword may come after the '??', so the body of the 'if' is left empty and
//  filled in by FinishErrorPropagationSites at the end of the function, when
//  Clang knows whether it is a coroutine.
//
//  While the operand or the return type of the enclosing function is
//  dependent the operator is kept as a UO_Try UnaryOperator and rebuilt by
//  TreeTransform on instantiation.
//
//===----------------------------------------------------------------------===//

#include "clang/AST/ASTContext.h"
#include "clang/AST/DeclCXX.h"
#include "clang/AST/DeclTemplate.h"
#include "clang/AST/Expr.h"
#include "clang/AST/ExprCXX.h"
#include "clang/Sema/Initialization.h"
#include "clang/Sema/Lookup.h"
#include "clang/Sema/Scope.h"
#include "clang/Sema/ScopeInfo.h"
#include "clang/Sema/Sema.h"

using namespace clang;

namespace {

enum class TryKind { Unsupported, Optional, Expected, Custom };

/// Classify the (non-dependent) operand type.
TryKind classifyOperand(QualType T) {
  T = T.getNonReferenceType().getUnqualifiedType();
  const auto *CTSD =
      dyn_cast_or_null<ClassTemplateSpecializationDecl>(T->getAsCXXRecordDecl());
  if (!CTSD)
    return TryKind::Unsupported;
  const ClassTemplateDecl *CTD = CTSD->getSpecializedTemplate();
  if (!CTD->getDeclContext()->getRedeclContext()->isStdNamespace())
    return TryKind::Unsupported;
  StringRef Name = CTD->getName();
  if (Name == "optional")
    return TryKind::Optional;
  if (Name == "expected")
    return TryKind::Expected;
  return TryKind::Unsupported;
}

/// View the lvalue 'E' as an xvalue of the same type (like std::move).
Expr *asXValue(Sema &S, Expr *E) {
  return ImplicitCastExpr::Create(S.Context, E->getType(), CK_NoOp, E, nullptr,
                                  VK_XValue, FPOptionsOverride());
}

/// Look up an unqualified name in namespace std (inline namespaces included).
bool lookupInStd(Sema &S, StringRef Name, SourceLocation Loc,
                 LookupResult &R) {
  NamespaceDecl *Std = S.getStdNamespace();
  if (!Std)
    return false;
  return S.LookupQualifiedName(R, Std) && !R.isAmbiguous();
}

/// Find a complete 'std::try_traits<remove_cvref_t<T>>', or a null type. The
/// primary template of the header is declared but not defined, so only a user
/// specialization is complete.
QualType lookupTryTraits(Sema &S, SourceLocation Loc, QualType OperandTy) {
  LookupResult R(S, &S.Context.Idents.get("try_traits"), Loc,
                 Sema::LookupOrdinaryName);
  if (!lookupInStd(S, "try_traits", Loc, R) || !R.isSingleResult())
    return QualType();
  auto *CTD = dyn_cast<ClassTemplateDecl>(R.getFoundDecl());
  if (!CTD)
    return QualType();
  QualType Arg = OperandTy.getNonReferenceType().getUnqualifiedType();
  TemplateArgumentListInfo Args(Loc, Loc);
  Args.addArgument(TemplateArgumentLoc(
      TemplateArgument(Arg), S.Context.getTrivialTypeSourceInfo(Arg, Loc)));
  QualType T = S.CheckTemplateIdType(TemplateName(CTD), Loc, Args);
  if (T.isNull() || !S.isCompleteType(Loc, T))
    return QualType();
  return T;
}

} // namespace

ExprResult Sema::BuildErrorPropagationExpr(Scope *S, SourceLocation OpLoc,
                                           Expr *Operand) {
  FunctionDecl *FD = getCurFunctionDecl(/*AllowLambda=*/true);
  if (!FD) {
    Diag(OpLoc, diag::err_try_outside_function) << "??";
    return ExprError();
  }
  // The failure value ('std::nullopt', 'std::unexpected<E>') is not the type
  // the function returns, so it cannot take part in return type deduction.
  // Clang deduces again at every 'return' of such a function, even after the
  // type is known, so this holds for the whole body.
  if (FD->getReturnType()->getContainedAutoType()) {
    Diag(OpLoc, diag::err_try_deduced_return_type) << "??";
    return ExprError();
  }

  // Placeholder types (overload sets, ...) must be resolved first.
  if (Operand->hasPlaceholderType()) {
    ExprResult R = CheckPlaceholderExpr(Operand);
    if (R.isInvalid())
      return ExprError();
    Operand = R.get();
  }

  // Keep the operator in the AST until both sides are known.
  if (Operand->isTypeDependent() ||
      (CurContext->isDependentContext() &&
       FD->getReturnType()->isDependentType())) {
    return UnaryOperator::Create(Context, Operand, UO_Try, Context.DependentTy,
                                 VK_PRValue, OK_Ordinary, OpLoc,
                                 /*CanOverflow=*/false,
                                 CurFPFeatureOverrides());
  }

  QualType OperandTy = Operand->getType();
  // A user specialization of std::try_traits wins over the built-in operands.
  QualType TraitsTy = lookupTryTraits(*this, OpLoc, OperandTy);
  TryKind Kind =
      TraitsTy.isNull() ? classifyOperand(OperandTy) : TryKind::Custom;
  if (Kind == TryKind::Unsupported) {
    Diag(OpLoc, diag::err_try_unsupported_operand)
        << OperandTy << "??" << Operand->getSourceRange();
    Diag(OpLoc, diag::note_try_supported_operands);
    return ExprError();
  }

  const bool OperandIsLValue = Operand->isLValue();

  // Build the failure value (what is returned) before touching the AST so that
  // a bad setup is diagnosed without leaving half-built state behind.
  ActOnStartStmtExpr();
  ActOnStartOfCompoundStmt(/*IsStmtExpr=*/true);
  auto Fail = [&]() -> ExprResult {
    ActOnFinishOfCompoundStmt();
    ActOnStmtExprError();
    return ExprError();
  };

  // auto&& __try_value = <operand>;
  QualType AutoRRef = Context.getAutoRRefDeductType();
  TypeSourceInfo *TSI = Context.getTrivialTypeSourceInfo(AutoRRef, OpLoc);
  VarDecl *VD = VarDecl::Create(
      Context, CurContext, OpLoc, OpLoc, &Context.Idents.get("__try_value"),
      AutoRRef, TSI, SC_None);
  VD->setImplicit();
  CurContext->addHiddenDecl(VD);
  AddInitializerToDecl(VD, Operand, /*DirectInit=*/false);
  if (VD->isInvalidDecl())
    return Fail();
  FinalizeDeclaration(VD);
  StmtResult DeclS =
      ActOnDeclStmt(ConvertDeclToDeclGroup(VD), OpLoc, OpLoc);
  if (DeclS.isInvalid())
    return Fail();

  auto MakeRef = [&]() -> Expr * {
    return BuildDeclRefExpr(VD, VD->getType().getNonReferenceType(), VK_LValue,
                            OpLoc);
  };
  // 'forward<decltype(__try_value)>(__try_value)'
  auto MakeForwarded = [&]() -> Expr * {
    Expr *Ref = MakeRef();
    return OperandIsLValue ? Ref : asXValue(*this, Ref);
  };

  // std::try_traits<T>::name(args...)
  TypeSourceInfo *TraitsTSI =
      TraitsTy.isNull() ? nullptr
                        : Context.getTrivialTypeSourceInfo(TraitsTy, OpLoc);
  auto CallTraits = [&](StringRef Name, Expr *Arg) -> ExprResult {
    CXXScopeSpec SS;
    SS.Extend(Context, TraitsTSI->getTypeLoc(), OpLoc);
    DeclarationNameInfo NI(&Context.Idents.get(Name), OpLoc);
    ExprResult Fn = BuildQualifiedDeclarationNameExpr(SS, NI, false);
    if (Fn.isInvalid())
      return ExprError();
    Expr *Args[] = {Arg};
    return BuildCallExpr(S, Fn.get(), OpLoc, Args, OpLoc);
  };

  // if (!__try_value) return <failure>;
  Expr *Test = MakeRef();
  if (Kind == TryKind::Custom) {
    ExprResult Has = CallTraits("has_value", Test);
    if (Has.isInvalid())
      return Fail();
    Test = Has.get();
  }
  ExprResult NotRes = BuildUnaryOp(S, OpLoc, UO_LNot, Test);
  if (NotRes.isInvalid())
    return Fail();
  ConditionResult Cond =
      ActOnCondition(S, OpLoc, NotRes.get(), ConditionKind::Boolean);
  if (Cond.isInvalid())
    return Fail();

  ExprResult Failure;
  if (Kind == TryKind::Custom) {
    Failure = CallTraits("residual", MakeForwarded());
  } else if (Kind == TryKind::Optional) {
    // std::nullopt
    LookupResult R(*this, &Context.Idents.get("nullopt"), OpLoc,
                   LookupOrdinaryName);
    if (!lookupInStd(*this, "nullopt", OpLoc, R)) {
      Diag(OpLoc, diag::err_try_unsupported_operand)
          << OperandTy << "??" << Operand->getSourceRange();
      return Fail();
    }
    CXXScopeSpec SS;
    Failure = BuildDeclarationNameExpr(SS, R, /*ADL=*/false);
  } else {
    // std::unexpected(fwd(__try_value).error())
    Expr *Fwd = MakeForwarded();
    CXXScopeSpec SS;
    DeclarationNameInfo NameInfo(&Context.Idents.get("error"), OpLoc);
    ExprResult Member =
        BuildMemberReferenceExpr(Fwd, Fwd->getType(), OpLoc, /*IsArrow=*/false,
                                 SS, SourceLocation(), nullptr, NameInfo,
                                 nullptr, S);
    if (Member.isInvalid())
      return Fail();
    ExprResult ErrVal = BuildCallToMemberFunction(S, Member.get(), OpLoc, {},
                                                  OpLoc);
    if (ErrVal.isInvalid())
      return Fail();

    LookupResult R(*this, &Context.Idents.get("unexpected"), OpLoc,
                   LookupOrdinaryName);
    if (!lookupInStd(*this, "unexpected", OpLoc, R) ||
        !R.isSingleResult() || !isa<ClassTemplateDecl>(R.getFoundDecl())) {
      Diag(OpLoc, diag::err_try_unsupported_operand)
          << OperandTy << "??" << Operand->getSourceRange();
      return Fail();
    }
    TemplateName TN(cast<ClassTemplateDecl>(R.getFoundDecl()));
    QualType Deduced = Context.getDeducedTemplateSpecializationType(
        TN, QualType(), /*IsDependent=*/false);
    TypeSourceInfo *DeducedTSI =
        Context.getTrivialTypeSourceInfo(Deduced, OpLoc);
    Expr *Args[] = {ErrVal.get()};
    Failure = BuildCXXTypeConstructExpr(DeducedTSI, OpLoc, Args, OpLoc,
                                        /*ListInitialization=*/false);
  }
  if (Failure.isInvalid())
    return Fail();

  // The early exit is a 'return', or a 'co_return' in a coroutine, and whether
  // this function is a coroutine is only known once its whole body has been
  // seen (a 'co_await' may follow the '??'). Leave the body empty for now and
  // fill it in at the end of the function, see FinishErrorPropagationSites.
  Stmt *EmptyBody = CompoundStmt::Create(Context, {}, FPOptionsOverride(),
                                         OpLoc, OpLoc);
  StmtResult IfS =
      ActOnIfStmt(OpLoc, IfStatementKind::Ordinary, OpLoc, /*InitStmt=*/nullptr,
                  Cond, OpLoc, EmptyBody, SourceLocation(), nullptr);
  if (IfS.isInvalid())
    return Fail();
  getCurFunction()->ErrorPropagationSites.push_back(
      {cast<IfStmt>(IfS.get()), Failure.get(), OpLoc, OperandTy,
       Operand->getSourceRange()});

  // *fwd(__try_value)
  ExprResult Value =
      Kind == TryKind::Custom
          ? CallTraits("value", MakeForwarded())
          : BuildUnaryOp(S, OpLoc, UO_Deref, MakeForwarded());
  if (Value.isInvalid())
    return Fail();
  Value = ActOnStmtExprResult(Value);
  if (Value.isInvalid())
    return Fail();
  StmtResult ValueS = ActOnExprStmt(Value, /*DiscardedValue=*/false);
  if (ValueS.isInvalid())
    return Fail();

  Stmt *Body[] = {DeclS.get(), IfS.get(), ValueS.get()};
  StmtResult Compound =
      ActOnCompoundStmt(OpLoc, OpLoc, Body, /*isStmtExpr=*/true);
  ActOnFinishOfCompoundStmt();
  if (Compound.isInvalid()) {
    ActOnStmtExprError();
    return ExprError();
  }

  return BuildStmtExpr(OpLoc, Compound.get(), OpLoc,
                       S ? getTemplateDepth(S) : 0);
}

void Sema::FinishErrorPropagationSites(FunctionDecl *FD) {
  sema::FunctionScopeInfo *FSI = getCurFunction();
  auto Sites = std::move(FSI->ErrorPropagationSites);
  FSI->ErrorPropagationSites.clear();
  const bool IsCoroutine = FSI->isCoroutine();

  for (auto &Site : Sites) {
    StmtResult Exit;
    if (IsCoroutine) {
      // Delivered to the promise: 'return_value' decides what is accepted.
      Exit = BuildCoreturnStmt(Site.Loc, Site.Failure);
    } else {
      // Diagnose the common mistake with a clearer message than the one of the
      // implicit conversion in the return statement.
      QualType RetTy = FD->getReturnType();
      if (!RetTy->isDependentType() && !RetTy->isUndeducedType()) {
        InitializedEntity Entity =
            InitializedEntity::InitializeResult(Site.Loc, RetTy);
        if (!CanPerformCopyInitialization(Entity, Site.Failure)) {
          Diag(Site.Loc, diag::err_try_cannot_propagate)
              << Site.OperandType << RetTy << Site.OperandRange;
          continue;
        }
      }
      Exit = BuildReturnStmt(Site.Loc, Site.Failure);
    }
    if (Exit.isUsable())
      Site.If->setThen(Exit.get());
  }
}
