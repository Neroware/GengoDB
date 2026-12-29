#include "gengodb/compiler/frontend/sparql/ast/_ast_printer.h"
#include "gengodb/compiler/frontend/sparql/ast/expression.h"
#include "gengodb/compiler/frontend/sparql/ast/graph_pattern.h"
#include "gengodb/compiler/frontend/sparql/ast/property_path.h"
#include "gengodb/compiler/frontend/sparql/ast/query_node.h"
#include "gengodb/compiler/frontend/sparql/ast/solution_modifier.h"
#include "gengodb/compiler/frontend/sparql/ast/term.h"

#include <stdexcept>

// (!) generated for testing purposes, will be removed later!

namespace gengodb::sparql::ast {
namespace {

template <class T>
std::string dumpList(const std::vector<std::shared_ptr<T>>& nodes) {
   std::string result;
   for (const auto& node : nodes) result += " " + dump(*node);
   return result;
}

std::string quote(const std::string& value) {
   std::string result = "\"";
   for (char c : value) {
      switch (c) {
         case '"': result += "\\\""; break;
         case '\\': result += "\\\\"; break;
         case '\n': result += "\\n"; break;
         case '\t': result += "\\t"; break;
         default: result += c;
      }
   }
   return result + "\"";
}

std::string dumpTerm(const Term& term) {
   switch (term.termType) {
      case TermType::VARIABLE: return "?" + static_cast<const Variable&>(term).name;
      case TermType::IRI: return "<" + static_cast<const Iri&>(term).iri + ">";
      case TermType::PREFIXED_NAME: {
         const auto& name = static_cast<const PrefixedName&>(term);
         return name.prefix + ":" + name.local;
      }
      case TermType::BLANK_NODE: {
         const auto& blankNode = static_cast<const BlankNode&>(term);
         return blankNode.anonymous ? "[]" : "_:" + blankNode.label;
      }
      case TermType::LITERAL: {
         const auto& literal = static_cast<const Literal&>(term);
         switch (literal.literalType) {
            case LiteralType::STRING: return quote(literal.lexicalForm);
            case LiteralType::LANG_STRING: return quote(literal.lexicalForm) + "@" + literal.langTag;
            case LiteralType::TYPED: return quote(literal.lexicalForm) + "^^" + dumpTerm(*literal.datatype);
            case LiteralType::INTEGER: return "(integer " + literal.lexicalForm + ")";
            case LiteralType::DECIMAL: return "(decimal " + literal.lexicalForm + ")";
            case LiteralType::DOUBLE: return "(double " + literal.lexicalForm + ")";
            case LiteralType::BOOLEAN: return literal.lexicalForm;
         }
         throw std::logic_error("dump: invalid LiteralType");
      }
   }
   throw std::logic_error("dump: invalid TermType");
}

std::string expressionTypeName(ExpressionType type) {
   switch (type) {
      case ExpressionType::VALUE: return "value";
      case ExpressionType::CONJUNCTION_OR: return "||";
      case ExpressionType::CONJUNCTION_AND: return "&&";
      case ExpressionType::COMPARE_EQUAL: return "=";
      case ExpressionType::COMPARE_NOTEQUAL: return "!=";
      case ExpressionType::COMPARE_LESSTHAN: return "<";
      case ExpressionType::COMPARE_GREATERTHAN: return ">";
      case ExpressionType::COMPARE_LESSTHANOREQUALTO: return "<=";
      case ExpressionType::COMPARE_GREATERTHANOREQUALTO: return ">=";
      case ExpressionType::OPERATOR_PLUS: return "+";
      case ExpressionType::OPERATOR_MINUS: return "-";
      case ExpressionType::OPERATOR_TIMES: return "*";
      case ExpressionType::OPERATOR_DIVIDE: return "/";
      case ExpressionType::OPERATOR_NOT: return "!";
      case ExpressionType::OPERATOR_UNARY_PLUS: return "u+";
      case ExpressionType::OPERATOR_UNARY_MINUS: return "u-";
      case ExpressionType::FUNCTION: return "function";
      case ExpressionType::AGGREGATE: return "aggregate";
   }
   throw std::logic_error("dump: invalid ExpressionType");
}

std::string aggregateName(AggregateType type) {
   switch (type) {
      case AggregateType::COUNT: return "count";
      case AggregateType::SUM: return "sum";
      case AggregateType::MIN: return "min";
      case AggregateType::MAX: return "max";
      case AggregateType::AVG: return "avg";
      case AggregateType::SAMPLE: return "sample";
      case AggregateType::GROUP_CONCAT: return "group_concat";
   }
   throw std::logic_error("dump: invalid AggregateType");
}

std::string dumpExpression(const Expression& expression) {
   switch (expression.exprClass) {
      case ExpressionClass::TERM: return dumpTerm(*static_cast<const TermExpression&>(expression).term);
      case ExpressionClass::CONJUNCTION: return "(" + expressionTypeName(expression.type) + dumpList(static_cast<const ConjunctionExpression&>(expression).children) + ")";
      case ExpressionClass::COMPARISON: {
         const auto& comparison = static_cast<const ComparisonExpression&>(expression);
         return "(" + expressionTypeName(expression.type) + " " + dump(*comparison.left) + " " + dump(*comparison.right) + ")";
      }
      case ExpressionClass::OPERATOR: return "(" + expressionTypeName(expression.type) + dumpList(static_cast<const OperatorExpression&>(expression).children) + ")";
      case ExpressionClass::FUNCTION: {
         const auto& function = static_cast<const FunctionExpression&>(expression);
         return "(" + (function.isBuiltin() ? function.builtinName : dumpTerm(*function.iri)) + dumpList(function.arguments) + ")";
      }
      case ExpressionClass::AGGREGATE: {
         const auto& aggregate = static_cast<const AggregateExpression&>(expression);
         std::string result = "(" + aggregateName(aggregate.aggregateType);
         if (aggregate.distinct) result += " distinct";
         result += aggregate.argument ? " " + dump(*aggregate.argument) : " *";
         if (aggregate.separator) result += " (separator " + quote(*aggregate.separator) + ")";
         return result + ")";
      }
   }
   throw std::logic_error("dump: invalid ExpressionClass");
}

std::string dumpPath(const PropertyPath& path) {
   switch (path.pathType) {
      case PathType::PREDICATE: return dumpTerm(*path.predicate);
      case PathType::INVERSE: return "(^" + dumpList(path.children) + ")";
      case PathType::SEQUENCE: return "(/" + dumpList(path.children) + ")";
      case PathType::ALTERNATIVE: return "(|" + dumpList(path.children) + ")";
      case PathType::ZERO_OR_ONE: return "(?" + dumpList(path.children) + ")";
      case PathType::ZERO_OR_MORE: return "(*" + dumpList(path.children) + ")";
      case PathType::ONE_OR_MORE: return "(+" + dumpList(path.children) + ")";
   }
   throw std::logic_error("dump: invalid PathType");
}

std::string dumpHedge(const Hedge& hedge) {
   switch (hedge.hedgeType) {
      case HedgeType::VERY: return "(hedge very)";
      case HedgeType::EXTREMELY: return "(hedge extremely)";
      case HedgeType::MORE_OR_LESS: return "(hedge more-or-less)";
      case HedgeType::NOT: return "(hedge not)";
      case HedgeType::CUSTOM: return "(hedge " + dumpTerm(*hedge.iri) + ")";
   }
   throw std::logic_error("dump: invalid HedgeType");
}

std::string dumpGraphPattern(const GraphPattern& pattern) {
   switch (pattern.patternType) {
      case GraphPatternType::GROUP: return "(group" + dumpList(static_cast<const GroupGraphPattern&>(pattern).elements) + ")";
      case GraphPatternType::TRIPLES_BLOCK: return "(triples" + dumpList(static_cast<const TriplesBlock&>(pattern).triples) + ")";
      case GraphPatternType::OPTIONAL: return "(optional " + dump(*static_cast<const OptionalGraphPattern&>(pattern).pattern) + ")";
      case GraphPatternType::UNION: return "(union" + dumpList(static_cast<const UnionGraphPattern&>(pattern).branches) + ")";
      case GraphPatternType::GRAPH: {
         const auto& graph = static_cast<const GraphGraphPattern&>(pattern);
         return "(graph " + dumpTerm(*graph.graph) + " " + dump(*graph.pattern) + ")";
      }
      case GraphPatternType::FILTER: return "(filter " + dump(*static_cast<const FilterPattern&>(pattern).constraint) + ")";
      case GraphPatternType::BIND: {
         const auto& bind = static_cast<const BindPattern&>(pattern);
         return "(bind " + dump(*bind.expression) + " " + dumpTerm(*bind.variable) + ")";
      }
      case GraphPatternType::TRUTH: {
         const auto& truth = static_cast<const TruthGraphPattern&>(pattern);
         return "(truth" + (truth.target ? " " + dumpTerm(*truth.target) : "") + (truth.hedge ? " " + dumpHedge(*truth.hedge) : "") + (truth.tnorm ? " (tnorm " + dumpTerm(*truth.tnorm) + ")" : "") + " " + dump(*truth.pattern) + ")";
      }
   }
   throw std::logic_error("dump: invalid GraphPatternType");
}

std::string dumpSolutionModifier(const SolutionModifier& modifier) {
   std::string result;
   if (!modifier.groupBy.empty()) result += " (group-by" + dumpList(modifier.groupBy) + ")";
   if (!modifier.having.empty()) result += " (having" + dumpList(modifier.having) + ")";
   if (!modifier.orderBy.empty()) result += " (order-by" + dumpList(modifier.orderBy) + ")";
   if (modifier.limit) result += " (limit " + std::to_string(*modifier.limit) + ")";
   if (modifier.offset) result += " (offset " + std::to_string(*modifier.offset) + ")";
   return result;
}

std::string dumpQuery(const QueryNode& query) {
   std::string result;
   switch (query.queryType) {
      case QueryType::SELECT: {
         const auto& select = static_cast<const SelectQuery&>(query);
         result = "(select";
         switch (select.modifier) {
            case SelectModifier::NONE: break;
            case SelectModifier::DISTINCT: result += " distinct"; break;
            case SelectModifier::REDUCED: result += " reduced"; break;
         }
         result += select.selectAll ? " *" : " (" + dumpList(select.projection).substr(1) + ")";
         break;
      }
      case QueryType::DESCRIBE: {
         const auto& describe = static_cast<const DescribeQuery&>(query);
         result = "(describe";
         result += describe.describeAll ? " *" : " (" + dumpList(describe.targets).substr(1) + ")";
         break;
      }
      case QueryType::ASK: result = "(ask"; break;
   }
   if (query.prologue) result += " " + dump(*query.prologue);
   result += dumpList(query.datasetClauses);
   if (query.where) result += " " + dump(*query.where);
   if (query.solutionModifier) result += dumpSolutionModifier(*query.solutionModifier);
   return result + ")";
}

} // namespace

std::string dump(const AstNode& node) {
   switch (node.nodeType) {
      case NodeType::QUERY: return dumpQuery(static_cast<const QueryNode&>(node));
      case NodeType::PROLOGUE: return "(prologue" + dumpList(static_cast<const Prologue&>(node).declarations) + ")";
      case NodeType::BASE_DECL: return "(base <" + static_cast<const BaseDecl&>(node).iri + ">)";
      case NodeType::PREFIX_DECL: {
         const auto& decl = static_cast<const PrefixDecl&>(node);
         return "(prefix " + decl.prefix + ": <" + decl.iri + ">)";
      }
      case NodeType::DATASET_CLAUSE: {
         const auto& clause = static_cast<const DatasetClause&>(node);
         return std::string(clause.named ? "(from-named " : "(from ") + dumpTerm(*clause.iri) + ")";
      }
      case NodeType::PROJECTION_ITEM: {
         const auto& item = static_cast<const ProjectionItem&>(node);
         if (!item.expression) return dumpTerm(*item.variable);
         return "(as " + dump(*item.expression) + " " + dumpTerm(*item.variable) + ")";
      }
      case NodeType::SOLUTION_MODIFIER: return "(modifiers" + dumpSolutionModifier(static_cast<const SolutionModifier&>(node)) + ")";
      case NodeType::GROUP_CONDITION: {
         const auto& condition = static_cast<const GroupCondition&>(node);
         if (!condition.alias) return dump(*condition.expression);
         return "(as " + dump(*condition.expression) + " " + dumpTerm(*condition.alias) + ")";
      }
      case NodeType::ORDER_CONDITION: {
         const auto& condition = static_cast<const OrderCondition&>(node);
         switch (condition.orderType) {
            case OrderType::DEFAULT: return dump(*condition.expression);
            case OrderType::ASCENDING: return "(asc " + dump(*condition.expression) + ")";
            case OrderType::DESCENDING: return "(desc " + dump(*condition.expression) + ")";
         }
         throw std::logic_error("dump: invalid OrderType");
      }
      case NodeType::GRAPH_PATTERN: return dumpGraphPattern(static_cast<const GraphPattern&>(node));
      case NodeType::HEDGE: return dumpHedge(static_cast<const Hedge&>(node));
      case NodeType::TRIPLE_PATTERN: {
         const auto& triple = static_cast<const TriplePattern&>(node);
         std::string predicate = triple.path ? dumpPath(*triple.path) : dumpTerm(*triple.predicate);
         std::string graph = triple.graph ? " (in " + dumpTerm(*triple.graph) + ")" : "";
         return "(triple " + dumpTerm(*triple.subject) + " " + predicate + " " + dumpTerm(*triple.object) + graph + ")";
      }
      case NodeType::PROPERTY_PATH: return dumpPath(static_cast<const PropertyPath&>(node));
      case NodeType::TERM: return dumpTerm(static_cast<const Term&>(node));
      case NodeType::EXPRESSION: return dumpExpression(static_cast<const Expression&>(node));
   }
   throw std::logic_error("dump: invalid NodeType");
}

} // namespace gengodb::sparql::ast
