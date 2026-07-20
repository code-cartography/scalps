#include <clang/AST/ASTContext.h>
#include <clang/AST/DeclCXX.h>
#include <clang/AST/DeclTemplate.h>
#include <clang/AST/RecursiveASTVisitor.h>
#include <clang/AST/TypeLoc.h>
#include <clang/ASTMatchers/ASTMatchFinder.h>
#include <clang/ASTMatchers/ASTMatchers.h>
#include <clang/Basic/Diagnostic.h>
#include <clang/Basic/SourceManager.h>
#include <clang/Frontend/CompilerInstance.h>
#include <clang/Index/USRGeneration.h>
#include <clang/Lex/Lexer.h>
#include <clang/Lex/PPCallbacks.h>
#include <clang/Lex/Preprocessor.h>
#include <clang/Tooling/ArgumentsAdjusters.h>
#include <clang/Tooling/CompilationDatabase.h>
#include <clang/Tooling/Tooling.h>
#include <llvm/ADT/SmallString.h>
#include <llvm/ADT/SmallVector.h>
#include <llvm/ADT/StringRef.h>
#include <llvm/Support/CommandLine.h>
#include <llvm/Support/Error.h>
#include <llvm/Support/StringSaver.h>
#include <clang/AST/Decl.h>
#include <clang/AST/DeclBase.h>
#include <clang/AST/Expr.h>
#include <clang/AST/ExprCXX.h>
#include <clang/AST/RawCommentList.h>
#include <clang/AST/Stmt.h>
#include <clang/AST/TemplateName.h>
#include <clang/AST/Type.h>
#include <clang/ASTMatchers/ASTMatchersInternal.h>
#include <clang/Basic/FileEntry.h>
#include <clang/Basic/SourceLocation.h>
#include <clang/Basic/Specifiers.h>
#include <llvm/ADT/ArrayRef.h>
#include <llvm/ADT/Twine.h>
#include <llvm/Support/Allocator.h>
#include <llvm/Support/Casting.h>
#include <algorithm>
#include <cctype>
#include <filesystem>
#include <optional>
#include <set>
#include <string>
#include <tuple>
#include <utility>
#include <vector>
#include <iterator>
#include <memory>
#include <stdexcept>
#include <variant>
#include <cstddef>

#include "scalps/extraction.hxx"
#include "scalps/compilation_database.hxx"
#include "scalps/definition.hxx"

namespace scalps {
namespace {

namespace fs = std::filesystem;
using clang::ast_matchers::MatchFinder;

std::vector<std::string>
expand_response_files(const CompilationCommand &command) {
    llvm::BumpPtrAllocator allocator;
    llvm::StringSaver saver{allocator};
    llvm::SmallVector<const char *, 16> arguments;
    arguments.reserve(command.arguments.size());
    for (const auto &argument : command.arguments) {
        arguments.push_back(saver.save(argument).data());
    }

    llvm::cl::ExpansionContext expansion{
        allocator, llvm::cl::TokenizeGNUCommandLine};
    expansion.setCurrentDir(command.directory.string()).setRelativeNames(true);
    if (auto error = expansion.expandResponseFiles(arguments)) {
        throw std::runtime_error("cannot expand response files for '" +
                                 command.project_file + "': " +
                                 llvm::toString(std::move(error)));
    }

    std::vector<std::string> expanded;
    expanded.reserve(arguments.size());
    for (const auto *argument : arguments) {
        expanded.emplace_back(argument);
    }
    return expanded;
}

class SingleCommandDatabase : public clang::tooling::CompilationDatabase {
public:
    SingleCommandDatabase(const CompilationCommand &command,
                          std::vector<std::string> arguments)
        : file_(command.file.string()),
          command_(command.directory.string(), file_, std::move(arguments),
                   command.output) {}

    std::vector<clang::tooling::CompileCommand> getCompileCommands(
        llvm::StringRef file) const override {
        if (file == file_) {
            return {command_};
        }
        return {};
    }

    std::vector<std::string> getAllFiles() const override { return {file_}; }

    std::vector<clang::tooling::CompileCommand> getAllCompileCommands()
        const override {
        return {command_};
    }

private:
    std::string file_;
    clang::tooling::CompileCommand command_;
};

class TranslationUnitDiagnostics : public clang::DiagnosticConsumer {
public:
    TranslationUnitDiagnostics(const LoadedCompilationDatabase &database,
                               const CompilationCommand &command)
        : project_root_(database.project_root), directory_(command.directory),
          translation_unit_(command.project_file) {}

    void HandleDiagnostic(clang::DiagnosticsEngine::Level level,
                          const clang::Diagnostic &info) override {
        clang::DiagnosticConsumer::HandleDiagnostic(level, info);
        if (level < clang::DiagnosticsEngine::Error) {
            return;
        }
        had_error_ = true;

        llvm::SmallString<256> formatted;
        info.FormatDiagnostic(formatted);

        ExtractionDiagnostic diagnostic;
        diagnostic.issue = ExtractionIssue::parse_failure;
        diagnostic.translation_unit = translation_unit_;
        diagnostic.file = translation_unit_;
        diagnostic.message = std::string(formatted);

        const auto location = info.getLocation();
        if (location.isValid() && info.hasSourceManager()) {
            const auto &source_manager = info.getSourceManager();
            const auto spelling = source_manager.getSpellingLoc(location);
            const auto filename = source_manager.getFilename(spelling);
            if (!filename.empty()) {
                fs::path path(filename.str());
                if (path.is_relative()) {
                    path = directory_ / path;
                }
                if (const auto relative =
                        project_relative_path(path, project_root_)) {
                    diagnostic.file = *relative;
                } else {
                    diagnostic.file = filename.str();
                }
            }
            bool invalid = false;
            diagnostic.line =
                source_manager.getSpellingLineNumber(spelling, &invalid);
            if (invalid) {
                diagnostic.line = 0;
            }
            invalid = false;
            diagnostic.column =
                source_manager.getSpellingColumnNumber(spelling, &invalid);
            if (invalid) {
                diagnostic.column = 0;
            }
        }
        diagnostics_.push_back(std::move(diagnostic));
    }

    bool had_error() const { return had_error_; }

    std::vector<ExtractionDiagnostic> take_diagnostics() {
        return std::move(diagnostics_);
    }

private:
    fs::path project_root_;
    fs::path directory_;
    std::string translation_unit_;
    bool had_error_ = false;
    std::vector<ExtractionDiagnostic> diagnostics_;
};

class DependencyCallbacks : public clang::PPCallbacks {
public:
    explicit DependencyCallbacks(std::set<fs::path> &files) : files_(files) {}

    void InclusionDirective(clang::SourceLocation, const clang::Token &,
                            llvm::StringRef, bool, clang::CharSourceRange,
                            clang::OptionalFileEntryRef file, llvm::StringRef,
                            llvm::StringRef, const clang::Module *, bool,
                            clang::SrcMgr::CharacteristicKind) override {
        if (file) {
            const auto real_path = file->getFileEntry().tryGetRealPathName();
            files_.emplace(real_path.empty() ? file->getName().str()
                                             : real_path.str());
        }
    }

private:
    std::set<fs::path> &files_;
};

class DependencyCapture : public clang::tooling::SourceFileCallbacks {
public:
    explicit DependencyCapture(std::set<fs::path> &files) : files_(files) {}

    bool handleBeginSource(clang::CompilerInstance &compiler) override {
        compiler.getPreprocessor().addPPCallbacks(
            std::make_unique<DependencyCallbacks>(files_));
        return true;
    }

private:
    std::set<fs::path> &files_;
};

std::string trim_right(std::string text) {
    while (!text.empty() &&
           std::isspace(static_cast<unsigned char>(text.back()))) {
        text.pop_back();
    }
    return text;
}

std::string qualified_name(const clang::NamedDecl &declaration) {
    return declaration.getQualifiedNameAsString();
}

class RelationshipVisitor
    : public clang::RecursiveASTVisitor<RelationshipVisitor> {
public:
    explicit RelationshipVisitor(DefinitionRecord &record) : record_(record) {}

    bool TraverseLambdaExpr(clang::LambdaExpr *) { return true; }

    bool TraverseCXXRecordDecl(clang::CXXRecordDecl *) { return true; }

    bool VisitCallExpr(clang::CallExpr *expression) {
        if (const auto *callee = expression->getDirectCallee()) {
            record_.direct_calls.push_back(qualified_name(*callee));
        }
        return true;
    }

    bool VisitCXXConstructExpr(clang::CXXConstructExpr *expression) {
        if (const auto *constructor = expression->getConstructor()) {
            record_.direct_calls.push_back(qualified_name(*constructor));
        }
        return true;
    }

    bool VisitMemberExpr(clang::MemberExpr *expression) {
        if (const auto *field =
                llvm::dyn_cast<clang::FieldDecl>(expression->getMemberDecl())) {
            record_.referenced_fields.push_back(qualified_name(*field));
        }
        return true;
    }

    bool VisitTypeLoc(clang::TypeLoc location) {
        if (const auto builtin = location.getAs<clang::BuiltinTypeLoc>()) {
            record_.referenced_types.push_back(builtin.getType().getAsString());
        } else if (const auto tag = location.getAs<clang::TagTypeLoc>()) {
            record_.referenced_types.push_back(qualified_name(*tag.getDecl()));
        } else if (const auto type = location.getAs<clang::TypedefTypeLoc>()) {
            record_.referenced_types.push_back(
                qualified_name(*type.getTypedefNameDecl()));
        } else if (const auto type =
                       location.getAs<clang::TemplateSpecializationTypeLoc>()) {
            if (const auto *declaration =
                    type.getTypePtr()->getTemplateName().getAsTemplateDecl()) {
                record_.referenced_types.push_back(
                    qualified_name(*declaration));
            }
        } else if (const auto type =
                       location.getAs<clang::InjectedClassNameTypeLoc>()) {
            record_.referenced_types.push_back(qualified_name(*type.getDecl()));
        }
        return true;
    }

private:
    DefinitionRecord &record_;
};

DefinitionKind definition_kind(const clang::FunctionDecl &declaration) {
    if (llvm::isa<clang::CXXConstructorDecl>(declaration)) {
        return DefinitionKind::constructor;
    }
    if (llvm::isa<clang::CXXDestructorDecl>(declaration)) {
        return DefinitionKind::destructor;
    }
    if (llvm::isa<clang::CXXConversionDecl>(declaration)) {
        return DefinitionKind::conversion_function;
    }
    if (llvm::isa<clang::CXXMethodDecl>(declaration)) {
        return DefinitionKind::method;
    }
    return DefinitionKind::function;
}

enum class DefinitionClassification {
    written_project_definition,
    external_definition,
    not_a_definition,
    implicit_declaration,
    function_local_definition,
    template_instantiation,
    compiler_generated_declaration,
    unlocated_compiler_generated_declaration,
    macro_generated_definition,
};

bool is_function_local(const clang::FunctionDecl &declaration) {
    for (auto *context = declaration.getLexicalDeclContext(); context;
         context = context->getParent()) {
        if (context->isFunctionOrMethod()) {
            return true;
        }
    }
    return false;
}

bool is_template_instantiation(const clang::FunctionDecl &declaration) {
    const auto is_excluded_kind = [](clang::TemplateSpecializationKind kind) {
        switch (kind) {
        case clang::TSK_ImplicitInstantiation:
        case clang::TSK_ExplicitInstantiationDeclaration:
        case clang::TSK_ExplicitInstantiationDefinition:
            return true;
        case clang::TSK_Undeclared:
        case clang::TSK_ExplicitSpecialization:
            return false;
        }
        return false;
    };

    const auto function_kind = declaration.getTemplateSpecializationKind();
    if (function_kind == clang::TSK_ExplicitSpecialization) {
        return false;
    }
    if (is_excluded_kind(function_kind)) {
        return true;
    }
    if (const auto *member = declaration.getMemberSpecializationInfo()) {
        return is_excluded_kind(member->getTemplateSpecializationKind());
    }
    return declaration.getInstantiatedFromMemberFunction() != nullptr;
}

DefinitionClassification classify_definition(
    const clang::FunctionDecl &declaration,
    const LoadedCompilationDatabase &database,
    const CompilationCommand &command, const clang::ASTContext &context) {
    const auto &source_manager = context.getSourceManager();
    if (!declaration.isThisDeclarationADefinition()) {
        return DefinitionClassification::not_a_definition;
    }
    if (is_function_local(declaration)) {
        return DefinitionClassification::function_local_definition;
    }

    const auto begin = declaration.getBeginLoc();
    const auto end = declaration.getEndLoc();
    if (begin.isInvalid() || end.isInvalid()) {
        return DefinitionClassification::
            unlocated_compiler_generated_declaration;
    }

    // A function whose declaration identity comes from a macro expansion has
    // no contiguous written C++ declaration. This includes test frameworks
    // that generate a function signature before a user-written body.
    const auto name_location = declaration.getLocation();
    bool generated_by_macro = false;
    if (begin.isMacroID()) {
        const auto invocation = source_manager.getExpansionRange(begin);
        const auto invocation_begin = invocation.getBegin();
        auto invocation_end = invocation.getEnd();
        if (invocation.isTokenRange()) {
            invocation_end = clang::Lexer::getLocForEndOfToken(
                invocation_end, 0, source_manager, context.getLangOpts());
        }
        const auto written_name = source_manager.getExpansionLoc(name_location);
        if (invocation_begin.isValid() && invocation_end.isValid() &&
            written_name.isValid() &&
            source_manager.getFileID(invocation_begin) ==
                source_manager.getFileID(written_name) &&
            source_manager.getFileID(invocation_begin) ==
                source_manager.getFileID(invocation_end)) {
            const auto invocation_begin_offset =
                source_manager.getFileOffset(invocation_begin);
            const auto invocation_end_offset =
                source_manager.getFileOffset(invocation_end);
            const auto name_offset = source_manager.getFileOffset(written_name);
            generated_by_macro = name_offset >= invocation_begin_offset &&
                                 name_offset < invocation_end_offset;
        }
    }
    const auto written_begin =
        generated_by_macro
            ? source_manager.getExpansionRange(name_location).getBegin()
            : source_manager.getFileLoc(begin);
    const auto filename = source_manager.getFilename(written_begin);
    if (filename.empty()) {
        return DefinitionClassification::
            unlocated_compiler_generated_declaration;
    }

    fs::path path(filename.str());
    if (path.is_relative()) {
        path = command.directory / path;
    }
    if (!project_relative_path(path, database.project_root)) {
        return DefinitionClassification::external_definition;
    }
    if (is_template_instantiation(declaration)) {
        return DefinitionClassification::template_instantiation;
    }
    const auto *method = llvm::dyn_cast<clang::CXXMethodDecl>(&declaration);
    if (method && method->getParent()->isLambda()) {
        return method->isLambdaStaticInvoker()
                   ? DefinitionClassification::compiler_generated_declaration
                   : DefinitionClassification::implicit_declaration;
    }
    if (declaration.isImplicit()) {
        return DefinitionClassification::implicit_declaration;
    }
    if (generated_by_macro) {
        return DefinitionClassification::macro_generated_definition;
    }
    return DefinitionClassification::written_project_definition;
}

struct ExtractedRange {
    SourceRange source_range;
    clang::FileID file_id;
    unsigned begin_offset = 0;
    unsigned end_offset = 0;
    llvm::StringRef buffer;
};

class DefinitionCallback : public MatchFinder::MatchCallback {
public:
    DefinitionCallback(const LoadedCompilationDatabase &database,
                       const CompilationCommand &command,
                       std::vector<DefinitionRecord> &definitions,
                       std::vector<ExtractionDiagnostic> &diagnostics,
                       std::vector<ExtractionExclusion> &exclusions,
                       std::size_t &ignored_compiler_generated_definitions,
                       std::size_t &ignored_template_instantiations,
                       std::size_t &skipped_definitions)
        : database_(database), command_(command), definitions_(definitions),
          diagnostics_(diagnostics), exclusions_(exclusions),
          ignored_compiler_generated_definitions_(
              ignored_compiler_generated_definitions),
          ignored_template_instantiations_(ignored_template_instantiations),
          skipped_definitions_(skipped_definitions) {}

    void run(const MatchFinder::MatchResult &result) override {
        const auto *declaration =
            result.Nodes.getNodeAs<clang::FunctionDecl>("definition");
        if (!declaration) {
            return;
        }
        const auto classification = classify_definition(
            *declaration, database_, command_, *result.Context);
        switch (classification) {
        case DefinitionClassification::compiler_generated_declaration:
            ++ignored_compiler_generated_definitions_;
            return;
        case DefinitionClassification::unlocated_compiler_generated_declaration:
            return;
        case DefinitionClassification::template_instantiation:
            ++ignored_template_instantiations_;
            return;
        case DefinitionClassification::macro_generated_definition:
            exclusions_.push_back(
                make_macro_exclusion(*declaration, *result.Context));
            return;
        case DefinitionClassification::written_project_definition:
            break;
        case DefinitionClassification::external_definition:
        case DefinitionClassification::not_a_definition:
        case DefinitionClassification::implicit_declaration:
        case DefinitionClassification::function_local_definition:
            return;
        }
        extract(*declaration, *result.Context);
    }

private:
    ExtractionExclusion make_macro_exclusion(
        const clang::FunctionDecl &declaration,
        const clang::ASTContext &context) const {
        const auto &source_manager = context.getSourceManager();
        const auto expansion =
            source_manager.getExpansionRange(declaration.getBeginLoc());
        const auto location = expansion.getBegin();

        ExtractionExclusion exclusion;
        exclusion.qualified_name = declaration.getQualifiedNameAsString();
        llvm::SmallVector<char, 128> usr;
        if (!clang::index::generateUSRForDecl(&declaration, usr)) {
            exclusion.declaration_identity.assign(usr.begin(), usr.end());
        } else {
            exclusion.declaration_identity = exclusion.qualified_name;
        }

        const auto filename = source_manager.getFilename(location);
        if (!filename.empty()) {
            fs::path path(filename.str());
            if (path.is_relative()) {
                path = command_.directory / path;
            }
            if (const auto relative =
                    project_relative_path(path, database_.project_root)) {
                exclusion.file = *relative;
            } else {
                exclusion.file = filename.str();
            }
        }
        bool invalid = false;
        exclusion.line =
            source_manager.getExpansionLineNumber(location, &invalid);
        if (invalid) {
            exclusion.line = 0;
        }
        invalid = false;
        exclusion.column =
            source_manager.getExpansionColumnNumber(location, &invalid);
        if (invalid) {
            exclusion.column = 0;
        }
        if (location.isValid()) {
            exclusion.byte_offset = source_manager.getFileOffset(location);
        }
        return exclusion;
    }

    void report(ExtractionIssue issue, const clang::SourceLocation location,
                const clang::SourceManager &source_manager,
                std::string message) {
        ExtractionDiagnostic diagnostic;
        diagnostic.issue = issue;
        diagnostic.translation_unit = command_.project_file;
        diagnostic.file = command_.project_file;
        diagnostic.message = std::move(message);

        if (location.isValid()) {
            const auto spelling = source_manager.getSpellingLoc(location);
            const auto filename = source_manager.getFilename(spelling);
            if (!filename.empty()) {
                fs::path path(filename.str());
                if (path.is_relative()) {
                    path = command_.directory / path;
                }
                if (const auto relative =
                        project_relative_path(path, database_.project_root)) {
                    diagnostic.file = *relative;
                } else {
                    diagnostic.file = filename.str();
                }
            }
            bool invalid = false;
            diagnostic.line =
                source_manager.getSpellingLineNumber(spelling, &invalid);
            if (invalid) {
                diagnostic.line = 0;
            }
            invalid = false;
            diagnostic.column =
                source_manager.getSpellingColumnNumber(spelling, &invalid);
            if (invalid) {
                diagnostic.column = 0;
            }
        }
        diagnostics_.push_back(std::move(diagnostic));
        ++skipped_definitions_;
    }

    std::optional<ExtractedRange> source_range(
        const clang::FunctionDecl &declaration, clang::ASTContext &context) {
        const auto &source_manager = context.getSourceManager();
        auto raw_begin = declaration.getBeginLoc();
        if (const auto *function_template =
                declaration.getDescribedFunctionTemplate()) {
            raw_begin = function_template->getBeginLoc();
        } else if (declaration.getTemplateSpecializationKind() ==
                       clang::TSK_ExplicitSpecialization &&
                   declaration.getNumTemplateParameterLists() != 0) {
            raw_begin =
                declaration.getTemplateParameterList(0)->getTemplateLoc();
        }
        const auto last_token = declaration.getEndLoc();
        if (raw_begin.isInvalid() || last_token.isInvalid()) {
            report(ExtractionIssue::unrepresentable_source, raw_begin,
                   source_manager, "definition has invalid source boundaries");
            return std::nullopt;
        }

        const auto file_range = clang::Lexer::makeFileCharRange(
            clang::CharSourceRange::getTokenRange(raw_begin, last_token),
            source_manager, context.getLangOpts());
        if (file_range.isInvalid()) {
            report(ExtractionIssue::unrepresentable_source, raw_begin,
                   source_manager,
                   "definition boundaries cannot be represented in one "
                   "written range");
            return std::nullopt;
        }

        const auto begin = file_range.getBegin();
        const auto end = file_range.getEnd();
        const auto filename = source_manager.getFilename(begin);
        if (filename.empty()) {
            report(ExtractionIssue::unrepresentable_source, begin,
                   source_manager, "definition has no written file");
            return std::nullopt;
        }
        fs::path path(filename.str());
        if (path.is_relative()) {
            path = command_.directory / path;
        }
        const auto project_file =
            project_relative_path(path, database_.project_root);
        if (!project_file) {
            report(ExtractionIssue::unrepresentable_source,
                   declaration.getLocation(), source_manager,
                   "definition range resolved outside the project root");
            return std::nullopt;
        }
        const auto begin_file = source_manager.getFileID(begin);
        const auto end_file = source_manager.getFileID(end);
        if (begin_file.isInvalid() || begin_file != end_file) {
            report(ExtractionIssue::unrepresentable_source, begin,
                   source_manager,
                   "definition boundaries are not in one written file");
            return std::nullopt;
        }

        bool invalid = false;
        const auto buffer = source_manager.getBufferData(begin_file, &invalid);
        if (invalid) {
            report(ExtractionIssue::unrepresentable_source, begin,
                   source_manager, "definition source text is unavailable");
            return std::nullopt;
        }
        const auto begin_offset = source_manager.getFileOffset(begin);
        const auto end_offset = source_manager.getFileOffset(end);
        if (end_offset < begin_offset || end_offset > buffer.size()) {
            report(ExtractionIssue::unrepresentable_source, begin,
                   source_manager, "definition byte range is invalid");
            return std::nullopt;
        }

        bool coordinate_invalid = false;
        const SourcePosition begin_position{
            source_manager.getSpellingLineNumber(begin, &coordinate_invalid),
            0,
            begin_offset,
        };
        if (coordinate_invalid) {
            report(ExtractionIssue::unrepresentable_source, begin,
                   source_manager, "definition start line is unavailable");
            return std::nullopt;
        }
        auto positioned_begin = begin_position;
        positioned_begin.column =
            source_manager.getSpellingColumnNumber(begin, &coordinate_invalid);
        if (coordinate_invalid) {
            report(ExtractionIssue::unrepresentable_source, begin,
                   source_manager, "definition start column is unavailable");
            return std::nullopt;
        }
        SourcePosition end_position{
            source_manager.getSpellingLineNumber(end, &coordinate_invalid),
            0,
            end_offset,
        };
        if (coordinate_invalid) {
            report(ExtractionIssue::unrepresentable_source, begin,
                   source_manager, "definition end line is unavailable");
            return std::nullopt;
        }
        end_position.column =
            source_manager.getSpellingColumnNumber(end, &coordinate_invalid);
        if (coordinate_invalid) {
            report(ExtractionIssue::unrepresentable_source, begin,
                   source_manager, "definition end column is unavailable");
            return std::nullopt;
        }

        return ExtractedRange{
            {*project_file, positioned_begin, end_position},
            begin_file,
            begin_offset,
            end_offset,
            buffer,
        };
    }

    void extract(const clang::FunctionDecl &declaration,
                 clang::ASTContext &context) {
        auto range = source_range(declaration, context);
        if (!range) {
            return;
        }

        llvm::SmallVector<char, 128> usr;
        if (clang::index::generateUSRForDecl(&declaration, usr)) {
            report(ExtractionIssue::usr_failure, declaration.getLocation(),
                   context.getSourceManager(),
                   "Clang could not generate a USR for the definition");
            return;
        }

        DefinitionRecord record;
        record.usr.assign(usr.begin(), usr.end());
        record.kind = definition_kind(declaration);
        record.qualified_name = declaration.getQualifiedNameAsString();
        record.unqualified_name = declaration.getNameAsString();
        record.source_range = range->source_range;
        record.context_begin = record.source_range.begin;

        const auto &source_manager = context.getSourceManager();
        if (const auto *comment =
                context.getRawCommentForDeclNoCache(&declaration)) {
            if (comment->isDocumentation()) {
                record.documentation = comment->getFormattedText(
                    source_manager, context.getDiagnostics());
                const auto comment_range = clang::Lexer::makeFileCharRange(
                    clang::CharSourceRange::getTokenRange(
                        comment->getSourceRange()),
                    source_manager, context.getLangOpts());
                if (!comment_range.isInvalid()) {
                    const auto comment_begin = comment_range.getBegin();
                    bool coordinate_invalid = false;
                    SourcePosition position{
                        source_manager.getSpellingLineNumber(
                            comment_begin, &coordinate_invalid),
                        0,
                        source_manager.getFileOffset(comment_begin),
                    };
                    if (!coordinate_invalid &&
                        source_manager.getFileID(comment_begin) ==
                            range->file_id &&
                        position.byte_offset <= range->begin_offset) {
                        position.column =
                            source_manager.getSpellingColumnNumber(
                                comment_begin, &coordinate_invalid);
                        if (!coordinate_invalid) {
                            record.context_begin = position;
                        }
                    }
                }
            }
        }

        unsigned signature_end = range->end_offset;
        const bool has_written_body =
            declaration.doesThisDeclarationHaveABody() &&
            !declaration.isDefaulted() && !declaration.isDeletedAsWritten();
        if (has_written_body) {
            const auto *body = declaration.getBody();
            const auto body_begin = body->getBeginLoc();
            const auto body_last_token = body->getEndLoc();
            if (body_begin.isInvalid() || body_last_token.isInvalid()) {
                report(ExtractionIssue::unrepresentable_source,
                       declaration.getLocation(), source_manager,
                       "function body has invalid boundaries");
                return;
            }
            const auto body_range = clang::Lexer::makeFileCharRange(
                clang::CharSourceRange::getTokenRange(body_begin,
                                                      body_last_token),
                source_manager, context.getLangOpts());
            const auto written_body_begin = body_range.getBegin();
            const auto body_end = body_range.getEnd();
            if (body_range.isInvalid() ||
                source_manager.getFileID(written_body_begin) !=
                    range->file_id ||
                source_manager.getFileID(body_end) != range->file_id) {
                report(ExtractionIssue::unrepresentable_source,
                       declaration.getLocation(), source_manager,
                       "function body is not in the definition's written file");
                return;
            }
            const auto body_begin_offset =
                source_manager.getFileOffset(written_body_begin);
            const auto body_end_offset = source_manager.getFileOffset(body_end);
            if (body_begin_offset < range->begin_offset ||
                body_end_offset < body_begin_offset ||
                body_end_offset > range->end_offset) {
                report(ExtractionIssue::unrepresentable_source,
                       declaration.getLocation(), source_manager,
                       "function body byte range is invalid");
                return;
            }
            signature_end = body_begin_offset;
            record.body = range->buffer
                              .substr(body_begin_offset,
                                      body_end_offset - body_begin_offset)
                              .str();
        }
        record.signature =
            trim_right(range->buffer
                           .substr(range->begin_offset,
                                   signature_end - range->begin_offset)
                           .str());

        RelationshipVisitor relationships(record);
        if (auto *type_source = declaration.getTypeSourceInfo()) {
            relationships.TraverseTypeLoc(type_source->getTypeLoc());
        }
        if (const auto *constructor =
                llvm::dyn_cast<clang::CXXConstructorDecl>(&declaration)) {
            for (const auto *initializer : constructor->inits()) {
                relationships.TraverseStmt(initializer->getInit());
                if (initializer->isMemberInitializer()) {
                    record.referenced_fields.push_back(
                        qualified_name(*initializer->getMember()));
                }
            }
        }
        if (has_written_body) {
            auto *body = declaration.getBody();
            relationships.TraverseStmt(body);
        }
        record.normalize_relationships();
        definitions_.push_back(std::move(record));
    }

    const LoadedCompilationDatabase &database_;
    const CompilationCommand &command_;
    std::vector<DefinitionRecord> &definitions_;
    std::vector<ExtractionDiagnostic> &diagnostics_;
    std::vector<ExtractionExclusion> &exclusions_;
    std::size_t &ignored_compiler_generated_definitions_;
    std::size_t &ignored_template_instantiations_;
    std::size_t &skipped_definitions_;
};

} // namespace

TranslationUnitExtractionResult extract_translation_unit(
    const LoadedCompilationDatabase &compilation_database,
    const CompilationCommand &command) {
    TranslationUnitExtractionResult result;
    result.translation_unit = command.project_file;
    std::vector<std::string> arguments;
    try {
        arguments = expand_response_files(command);
    } catch (const std::runtime_error &error) {
        result.diagnostics.push_back(
            {ExtractionIssue::parse_failure, command.project_file,
             command.project_file, 0, 0, error.what()});
        return result;
    }
    std::vector<DefinitionRecord> definitions;
    std::vector<ExtractionDiagnostic> definition_diagnostics;
    std::vector<ExtractionExclusion> exclusions;
    std::size_t ignored_compiler_generated_definitions = 0;
    std::size_t ignored_template_instantiations = 0;
    std::size_t skipped_definitions = 0;
    std::set<fs::path> dependency_files{command.file};

    DefinitionCallback callback(
        compilation_database, command, definitions, definition_diagnostics,
        exclusions, ignored_compiler_generated_definitions,
        ignored_template_instantiations, skipped_definitions);
    MatchFinder finder;
    finder.addMatcher(clang::ast_matchers::functionDecl(
                          clang::ast_matchers::isDefinition())
                          .bind("definition"),
                      &callback);

    SingleCommandDatabase database(command, std::move(arguments));
    clang::tooling::ClangTool tool(database, {command.file.string()});
    tool.appendArgumentsAdjuster(clang::tooling::getInsertArgumentAdjuster(
        {"-resource-dir=" SCALPS_CLANG_RESOURCE_DIRECTORY},
        clang::tooling::ArgumentInsertPosition::END));
    TranslationUnitDiagnostics clang_diagnostics(compilation_database,
                                                  command);
    tool.setDiagnosticConsumer(&clang_diagnostics);
    tool.setPrintErrorMessage(false);
    DependencyCapture dependency_capture(dependency_files);
    const auto status = tool.run(clang::tooling::newFrontendActionFactory(
                                     &finder, &dependency_capture)
                                     .get());

    result.diagnostics = clang_diagnostics.take_diagnostics();
    result.successful = status == 0 && !clang_diagnostics.had_error();
    if (!result.successful) {
        if (result.diagnostics.empty()) {
            result.diagnostics.push_back(
                {ExtractionIssue::parse_failure, command.project_file,
                 command.project_file, 0, 0,
                 "Clang failed to process the translation unit"});
        }
        return result;
    }

    result.ignored_compiler_generated_definitions =
        ignored_compiler_generated_definitions;
    result.ignored_template_instantiations = ignored_template_instantiations;
    result.skipped_definitions = skipped_definitions;
    result.appearances = std::move(definitions);
    result.dependencies.assign(dependency_files.begin(), dependency_files.end());
    result.exclusions = std::move(exclusions);
    result.diagnostics.insert(
        result.diagnostics.begin(),
        std::make_move_iterator(definition_diagnostics.begin()),
        std::make_move_iterator(definition_diagnostics.end()));
    return result;
}

ExtractionResult compose_extraction_results(
    std::vector<TranslationUnitExtractionResult> translation_units) {
    ExtractionResult result;
    result.attempted_translation_units = translation_units.size();

    for (std::size_t command_index = 0;
         command_index < translation_units.size(); ++command_index) {
        auto &translation_unit = translation_units[command_index];
        if (!translation_unit.successful) {
            ++result.failed_translation_units;
        } else {
            ++result.successful_translation_units;
            result.ignored_compiler_generated_definitions +=
                translation_unit.ignored_compiler_generated_definitions;
            result.ignored_template_instantiations +=
                translation_unit.ignored_template_instantiations;
            result.skipped_definitions += translation_unit.skipped_definitions;
            result.dependencies.push_back({
                command_index, std::move(translation_unit.dependencies)});
            for (auto &definition : translation_unit.appearances) {
                result.appearances.push_back(
                    {translation_unit.translation_unit, std::move(definition),
                     command_index});
            }
            result.exclusions.insert(
                result.exclusions.end(),
                std::make_move_iterator(translation_unit.exclusions.begin()),
                std::make_move_iterator(translation_unit.exclusions.end()));
        }
        result.diagnostics.insert(
            result.diagnostics.end(),
            std::make_move_iterator(translation_unit.diagnostics.begin()),
            std::make_move_iterator(translation_unit.diagnostics.end()));
    }
    std::set<std::tuple<ExtractionExclusionReason, std::string, std::size_t,
                        std::string>>
        seen_exclusions;
    result.exclusions.erase(
        std::remove_if(result.exclusions.begin(), result.exclusions.end(),
                       [&seen_exclusions](const auto &exclusion) {
                           return !seen_exclusions
                                       .emplace(exclusion.reason,
                                                exclusion.file,
                                                exclusion.byte_offset,
                                                exclusion.declaration_identity)
                                       .second;
                       }),
        result.exclusions.end());
    result.excluded_macro_generated_definitions = result.exclusions.size();
    return result;
}

ExtractionResult extract_definitions(
    const LoadedCompilationDatabase &compilation_database,
    const ExtractionProgressCallback &progress) {
    std::vector<TranslationUnitExtractionResult> translation_units;
    translation_units.reserve(compilation_database.commands.size());
    for (std::size_t command_index = 0;
         command_index < compilation_database.commands.size();
         ++command_index) {
        const auto &command = compilation_database.commands[command_index];
        if (progress) {
            progress({command_index + 1, compilation_database.commands.size(),
                      command.project_file});
        }
        translation_units.push_back(
            extract_translation_unit(compilation_database, command));
    }
    return compose_extraction_results(std::move(translation_units));
}

} // namespace scalps
