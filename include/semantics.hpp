#pragma once

#include "ast.hpp"
#include <spirv/unified1/spirv.hpp>
namespace spirv = spv;

#include <string>
#include <map>
#include <vector>
#include <memory>
#include <set>

namespace cobolv {

struct ResourceInfo {
    OrganizationType organization;
    AccessMode accessMode;
    std::string format;
    DataType recordType;
    BaseType sampledType;
    bool coherent;
    bool volatile_;
};

struct Symbol {
    std::string name;
    DataType type;
    ResourceInfo resourceInfo;
    std::string hardwareName;
    bool isResource = false;
    bool isBuiltIn = false;
    int location = -1;
    InterpolationMode interpolation = InterpolationMode::NONE;
    int occursCount = 0;
    bool isBased = false;
    bool isUnbounded = false;
    bool hasUnboundedMember = false;
    spirv::StorageClass storageClass = spirv::StorageClassMax;
};

class SemanticAnalyzer {
public:
    void analyze(const ProgramNode& program);
    std::set<spirv::Capability> getRequiredCapabilities() const { return requiredCapabilities; }
    ShaderStage getShaderStage() const { return shaderStage; }
    const std::map<std::string, Symbol>& getSymbolTable() const { return symbolTable; }
    
    DataType getExpressionType(const ExpressionNode& expr);

private:
    std::map<std::string, Symbol> symbolTable;
    std::set<spirv::Capability> requiredCapabilities;
    Int3 localSize = {1, 1, 1};
    SectionType currentSection = SectionType::PROCEDURE;
    // Out-of-line PERFORM: paragraphs of the PROCEDURE DIVISION, and which paragraphs
    // each one PERFORMs (for recursion detection).
    std::map<std::string, const SectionNode*> paragraphs;
    std::map<std::string, std::set<std::string>> performEdges;
    std::string currentParagraph;
    std::map<std::string, const DataItemNode*> basedRecords;
    std::map<std::string, const DataItemNode*> typedefRecords;
    std::map<std::string, std::string> basedRecordTypes; // based record name -> canonical layout name
    std::vector<const DataItemNode*> pointerItems;
    bool inBasedRecord = false;
    void collectParagraphs(const DivisionNode& procedure);
    void validatePerformGraph();
    void validatePointerTargets();
    const DataItemNode* getBasedLayoutNode(const std::string& recordName) const;
    ShaderStage shaderStage = ShaderStage::COMPUTE;

    void visitDivision(const DivisionNode& division);
    void visitSection(const SectionNode& section);
    void visitNode(const AstNode& node);
    
    void visitSelect(const SelectNode& select);
    void visitFileDescription(const FileDescriptionNode& fd);
    void visitDataItem(const DataItemNode& item);
    void visitStatement(const StatementNode& stmt);
    
    void validateRead(const ReadNode& read);
    void validateWrite(const WriteNode& write);
    void validateAtomicOp(const AtomicOpNode& atomic);
    void validateCohortOp(const CohortOpNode& cohort);
    void validateMove(const MoveNode& move);
    void validateSetAddress(const SetAddressNode& setAddr);
    void validateCall(const CallNode& call);
    void validateSync(const SyncStatementNode& sync);
    void validateInquire(const InquireStatementNode& inquire);
    void validateDiscard(const DiscardNode& discard);
    void validateInterpolate(const InterpolateNode& interpolate);
    void validateRayQueryStart(const RayQueryStartNode& start);
    void validateRayQueryInquire(const InquireStatementNode& inquire);
    const Symbol& requireRayQuery(const std::string& name, const std::string& statement);


    
    bool areTypesCompatible(const DataType& source, const DataType& target);
    bool isRelational(TokenType op);
    bool isBitwise(TokenType op);
    int getExpectedCoordinateSize(OrganizationType org);
    int getExpectedGradientSize(OrganizationType org);
    
    void error(const std::string& message, int line, int column);
    static bool containsGoBack(const std::vector<std::unique_ptr<StatementNode>>& statements);
    const Symbol& getSymbol(const std::string& name);
};

} // namespace cobolv
