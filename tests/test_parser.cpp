#include <gtest/gtest.h>
#include "lexer.hpp"
#include "parser.hpp"

using namespace cobolv;

TEST(ParserTest, ParseMinimalShader) {
    const std::string source = R"(
IDENTIFICATION DIVISION.
PROGRAM-ID. BRIGHTNESS-FILTER.
DATA DIVISION.
PROCEDURE DIVISION.
    MAIN-LOGIC.
        GOBACK.
)";
    Lexer lexer(source);
    auto tokens = lexer.tokenize();
    Parser parser(tokens);
    auto program = parser.parse();

    ASSERT_NE(program, nullptr);
    EXPECT_EQ(program->programId, "BRIGHTNESS-FILTER");
    
    // We expect 3 divisions: IDENTIFICATION, DATA, PROCEDURE
    ASSERT_EQ(program->divisions.size(), 3);
    
    // Check Identification Division (implicitly handled by programId for now, 
    // but should be in the list)
    EXPECT_EQ(program->divisions[0]->divisionType, TokenType::IDENTIFICATION);

    // Check Data Division
    EXPECT_EQ(program->divisions[1]->divisionType, TokenType::DATA);

    // Check Procedure Division
    auto* procDiv = program->divisions[2].get();
    ASSERT_EQ(procDiv->divisionType, TokenType::PROCEDURE);
    ASSERT_EQ(procDiv->sections.size(), 1);
    EXPECT_EQ(procDiv->sections[0]->name, "MAIN-LOGIC");
    ASSERT_EQ(procDiv->sections[0]->children.size(), 1);
    EXPECT_EQ(procDiv->sections[0]->children[0]->getType(), AstNodeType::STATEMENT);
}

TEST(ParserTest, ParseDataDeclarations) {
    const std::string source = R"(
IDENTIFICATION DIVISION.
PROGRAM-ID. DATA-TEST.
DATA DIVISION.
WORKING-STORAGE SECTION.
    01  MY-VAR PIC FLOAT.
    01  VEC-VAR PIC V(3).
PROCEDURE DIVISION.
    MAIN-LOGIC.
        GOBACK.
)";
    Lexer lexer(source);
    auto tokens = lexer.tokenize();
    Parser parser(tokens);
    auto program = parser.parse();

    ASSERT_NE(program, nullptr);
    ASSERT_EQ(program->divisions.size(), 3);

    // Check Data Division
    auto* dataDiv = program->divisions[1].get();
    ASSERT_EQ(dataDiv->divisionType, TokenType::DATA);
    ASSERT_EQ(dataDiv->sections.size(), 1);
    EXPECT_EQ(dataDiv->sections[0]->name, "WORKING-STORAGE");
    
    auto& children = dataDiv->sections[0]->children;
    ASSERT_EQ(children.size(), 2);
    
    EXPECT_EQ(children[0]->getType(), AstNodeType::DATA_ITEM);
    EXPECT_EQ(children[1]->getType(), AstNodeType::DATA_ITEM);
}

TEST(ParserTest, ParseComplexDataTypes) {
    const std::string source = R"(
IDENTIFICATION DIVISION.
PROGRAM-ID. COMPLEX-DATA-TEST.
DATA DIVISION.
WORKING-STORAGE SECTION.
    01  INT-VEC   PIC IV(3).
    01  MAT-RECT  PIC M(4,2).
PROCEDURE DIVISION.
    MAIN-LOGIC.
        GOBACK.
)";
    Lexer lexer(source);
    auto tokens = lexer.tokenize();
    Parser parser(tokens);
    auto program = parser.parse();

    ASSERT_NE(program, nullptr);
    auto* dataDiv = program->divisions[1].get();
    auto& children = dataDiv->sections[0]->children;
    ASSERT_EQ(children.size(), 2);
    
    auto* item1 = static_cast<DataItemNode*>(children[0].get());
    EXPECT_EQ(item1->name, "INT-VEC");
    EXPECT_EQ(item1->dataType.baseType, BaseType::INT);
    EXPECT_EQ(item1->dataType.vectorSize, 3);

    auto* item2 = static_cast<DataItemNode*>(children[1].get());
    EXPECT_EQ(item2->name, "MAT-RECT");
    EXPECT_EQ(item2->dataType.baseType, BaseType::FLOAT);
    EXPECT_EQ(item2->dataType.matrixRows, 4);
    EXPECT_EQ(item2->dataType.matrixCols, 2);
}

TEST(ParserTest, ParseRayQueryTraversal) {
    const std::string source = R"(
IDENTIFICATION DIVISION.
PROGRAM-ID. RQ.
INPUT-OUTPUT SECTION.
FILE-CONTROL.
    SELECT SCENE ASSIGN TO "GPU-SCENE-0-0"
        ORGANIZATION IS ACCELERATION-STRUCTURE.
DATA DIVISION.
WORKING-STORAGE SECTION.
01 Q USAGE IS RAY-QUERY.
01 DONE-FLAG PIC U.
PROCEDURE DIVISION.
    MAIN-LOGIC.
        START Q ON SCENE FROM O TOWARDS D RANGE 0.0 THRU 9.0
            WITH FLAGS OPAQUE TERMINATE-ON-FIRST-HIT CULL-MASK 3.
        READ Q NEXT CANDIDATE
            AT END MOVE 1 TO DONE-FLAG
            NOT AT END CONFIRM Q TERMINATE Q
        END-READ.
        INQUIRE Q COMMITTED FOR DISTANCE GIVING T.
        GOBACK.
)";
    Lexer lexer(source);
    auto tokens = lexer.tokenize();
    Parser parser(tokens);
    auto program = parser.parse();

    // SELECT organization
    auto* ioDiv = program->divisions[1].get();
    auto* sel = dynamic_cast<const SelectNode*>(ioDiv->sections[0]->children[0].get());
    ASSERT_NE(sel, nullptr);
    EXPECT_EQ(sel->organization, OrganizationType::ACCELERATION_STRUCTURE);

    // USAGE IS RAY-QUERY
    auto* dataDiv = program->divisions[2].get();
    auto* q = dynamic_cast<const DataItemNode*>(dataDiv->sections[0]->children[0].get());
    ASSERT_NE(q, nullptr);
    EXPECT_EQ(q->dataType.baseType, BaseType::RAY_QUERY);

    auto& stmts = program->divisions[3]->sections[0]->children;
    ASSERT_EQ(stmts.size(), 4);

    auto* start = dynamic_cast<const RayQueryStartNode*>(stmts[0].get());
    ASSERT_NE(start, nullptr);
    EXPECT_EQ(start->queryName, "Q");
    EXPECT_EQ(start->sceneName, "SCENE");
    EXPECT_EQ(start->rayFlags, RayFlags::OPAQUE | RayFlags::TERMINATE_ON_FIRST_HIT);
    EXPECT_NE(start->cullMask, nullptr);

    // NOT AT END must stop the AT END branch (MOVE's destination must not swallow NOT).
    auto* read = dynamic_cast<const RayQueryReadNode*>(stmts[1].get());
    ASSERT_NE(read, nullptr);
    ASSERT_EQ(read->atEnd.size(), 1);
    EXPECT_NE(dynamic_cast<const MoveNode*>(read->atEnd[0].get()), nullptr);
    ASSERT_EQ(read->notAtEnd.size(), 2);
    EXPECT_NE(dynamic_cast<const RayQueryConfirmNode*>(read->notAtEnd[0].get()), nullptr);
    EXPECT_NE(dynamic_cast<const RayQueryTerminateNode*>(read->notAtEnd[1].get()), nullptr);

    auto* inq = dynamic_cast<const InquireStatementNode*>(stmts[2].get());
    ASSERT_NE(inq, nullptr);
    EXPECT_EQ(inq->queryType, InquireQueryType::RAY_QUERY);
    EXPECT_EQ(inq->intersection, RayQueryIntersection::COMMITTED);
    EXPECT_EQ(inq->rayProperty, RayQueryProperty::DISTANCE);
}

TEST(ParserTest, ParsePerformParagraphForms) {
    const std::string source = R"(
IDENTIFICATION DIVISION.
PROGRAM-ID. PERFORM-FORMS.
DATA DIVISION.
WORKING-STORAGE SECTION.
01 N PIC I VALUE 3.
01 I PIC I.
PROCEDURE DIVISION.
    MAIN-LOGIC.
        PERFORM STEP
        PERFORM STEP N TIMES
        PERFORM STEP UNTIL N > 0
        PERFORM STEP VARYING I FROM 0 BY 1 UNTIL I >= N
        PERFORM N TIMES
            MOVE 1 TO I
        END-PERFORM
        PERFORM N + 1 TIMES
            MOVE 2 TO I
        END-PERFORM
        PERFORM STEP.
    STEP.
        MOVE 0 TO I.
)";
    Lexer lexer(source);
    Parser parser(lexer.tokenize());
    auto program = parser.parse();

    const auto& procedure = *program->divisions.back();
    ASSERT_EQ(procedure.sections.size(), 2u);
    EXPECT_EQ(procedure.sections[1]->name, "STEP");
    const auto& stmts = procedure.sections[0]->children;
    ASSERT_EQ(stmts.size(), 7u);

    auto calledParagraph = [](const AstNode* node) -> std::string {
        auto call = dynamic_cast<const PerformParagraphNode*>(node);
        return call ? call->paragraphName : "";
    };
    auto loopCalling = [&](const AstNode* node) -> const PerformStatementNode* {
        auto loop = dynamic_cast<const PerformStatementNode*>(node);
        if (!loop || loop->body.size() != 1 || calledParagraph(loop->body[0].get()) != "STEP") return nullptr;
        return loop;
    };

    EXPECT_EQ(calledParagraph(stmts[0].get()), "STEP");

    auto times = loopCalling(stmts[1].get());
    ASSERT_NE(times, nullptr);
    EXPECT_NE(times->timesExpr, nullptr);

    auto until = loopCalling(stmts[2].get());
    ASSERT_NE(until, nullptr);
    EXPECT_NE(until->untilExpr, nullptr);
    EXPECT_EQ(until->varyingVar, nullptr);

    auto varying = loopCalling(stmts[3].get());
    ASSERT_NE(varying, nullptr);
    EXPECT_NE(varying->varyingVar, nullptr);

    // An identifier followed by TIMES or an operator is an inline loop's count.
    for (size_t i : {4u, 5u}) {
        auto inlineLoop = dynamic_cast<const PerformStatementNode*>(stmts[i].get());
        ASSERT_NE(inlineLoop, nullptr) << i;
        EXPECT_NE(inlineLoop->timesExpr, nullptr) << i;
        ASSERT_EQ(inlineLoop->body.size(), 1u) << i;
        EXPECT_NE(dynamic_cast<const MoveNode*>(inlineLoop->body[0].get()), nullptr) << i;
    }

    // A call ending the paragraph does not swallow the next paragraph's name.
    EXPECT_EQ(calledParagraph(stmts[6].get()), "STEP");
}

TEST(ParserTest, ParseBufferDeviceAddress) {
    std::string source = R"(
        IDENTIFICATION DIVISION.
        PROGRAM-ID. BDA-PARSE.
        DATA DIVISION.
        LINKAGE SECTION.
        01 NODE-REC BASED LAYOUT IS SCALAR.
            05 VAL PIC FLOAT.
            05 NEXT-PTR USAGE IS POINTER TO NODE-REC.
            05 ITEMS PIC V(4) OCCURS UNBOUNDED TIMES.
        WORKING-STORAGE SECTION.
        01 SAVED USAGE IS POINTER TO NODE-REC.
        PROCEDURE DIVISION.
            MAIN-LOGIC.
                SET ADDRESS OF NODE-REC TO SAVED.
                SET ADDRESS OF NODE-REC UP BY 1.
                SET ADDRESS OF NODE-REC DOWN BY 2.
                MOVE ADDRESS OF NODE-REC TO SAVED.
                GOBACK.
    )";

    Lexer lexer(source);
    auto tokens = lexer.tokenize();
    Parser parser(tokens);
    auto ast = parser.parse();
    ASSERT_NE(ast, nullptr);

    const DataItemNode* basedRec = nullptr;
    const SectionNode* mainPara = nullptr;
    for (const auto& div : ast->divisions) {
        if (div->divisionType == TokenType::DATA) {
            for (const auto& sec : div->sections) {
                if (sec->getSectionType() == SectionType::LINKAGE) {
                    ASSERT_EQ(sec->children.size(), 1u);
                    basedRec = dynamic_cast<const DataItemNode*>(sec->children[0].get());
                }
            }
        } else if (div->divisionType == TokenType::PROCEDURE) {
            ASSERT_EQ(div->sections.size(), 1u);
            mainPara = div->sections[0].get();
        }
    }

    ASSERT_NE(basedRec, nullptr);
    EXPECT_TRUE(basedRec->isBased);
    EXPECT_EQ(basedRec->layout, LayoutType::SCALAR);
    ASSERT_EQ(basedRec->children.size(), 3u);
    EXPECT_TRUE(basedRec->children[1]->isPointer);
    EXPECT_EQ(basedRec->children[1]->pointerTo, "NODE-REC");
    EXPECT_TRUE(basedRec->children[2]->isUnbounded);

    ASSERT_NE(mainPara, nullptr);
    ASSERT_GE(mainPara->children.size(), 4u);
    auto s0 = dynamic_cast<const SetAddressNode*>(mainPara->children[0].get());
    auto s1 = dynamic_cast<const SetAddressNode*>(mainPara->children[1].get());
    auto s2 = dynamic_cast<const SetAddressNode*>(mainPara->children[2].get());
    auto m3 = dynamic_cast<const MoveNode*>(mainPara->children[3].get());
    ASSERT_NE(s0, nullptr); EXPECT_EQ(s0->mode, SetAddressNode::Mode::ASSIGN);
    ASSERT_NE(s1, nullptr); EXPECT_EQ(s1->mode, SetAddressNode::Mode::UP_BY);
    ASSERT_NE(s2, nullptr); EXPECT_EQ(s2->mode, SetAddressNode::Mode::DOWN_BY);
    ASSERT_NE(m3, nullptr); EXPECT_NE(dynamic_cast<const AddressOfNode*>(m3->source.get()), nullptr);
}

TEST(ParserTest, ParseTypedefAndTypeBased) {
    std::string source = R"(
        IDENTIFICATION DIVISION.
        PROGRAM-ID. TYPEDEF-PARSE.
        DATA DIVISION.
        LINKAGE SECTION.
        01 NODE-T IS TYPEDEF LAYOUT IS STD430.
            05 VAL PIC FLOAT.
            05 NEXT-P USAGE IS POINTER TO NODE-T.
        01 CURR-NODE TYPE NODE-T BASED.
        01 NEXT-NODE BASED TYPE NODE-T.
        PROCEDURE DIVISION.
            MAIN-LOGIC.
                SET ADDRESS OF NEXT-NODE TO NEXT-P OF CURR-NODE.
                GOBACK.
    )";

    Lexer lexer(source);
    auto tokens = lexer.tokenize();
    Parser parser(tokens);
    auto ast = parser.parse();
    ASSERT_NE(ast, nullptr);

    const SectionNode* linkage = nullptr;
    for (const auto& div : ast->divisions) {
        if (div->divisionType == TokenType::DATA) {
            for (const auto& sec : div->sections) {
                if (sec->getSectionType() == SectionType::LINKAGE) linkage = sec.get();
            }
        }
    }
    ASSERT_NE(linkage, nullptr);
    ASSERT_EQ(linkage->children.size(), 3u);

    auto td = dynamic_cast<const DataItemNode*>(linkage->children[0].get());
    auto w1 = dynamic_cast<const DataItemNode*>(linkage->children[1].get());
    auto w2 = dynamic_cast<const DataItemNode*>(linkage->children[2].get());
    ASSERT_NE(td, nullptr);
    ASSERT_NE(w1, nullptr);
    ASSERT_NE(w2, nullptr);

    EXPECT_TRUE(td->isTypedef);
    EXPECT_FALSE(td->isBased);
    EXPECT_EQ(td->children.size(), 2u);

    EXPECT_TRUE(w1->isBased);
    EXPECT_EQ(w1->typeName, "NODE-T");
    EXPECT_TRUE(w1->children.empty());

    EXPECT_TRUE(w2->isBased);
    EXPECT_EQ(w2->typeName, "NODE-T");
    EXPECT_TRUE(w2->children.empty());
}
