#ifndef GENGODB_COMPILER_FRONTEND_SPARQL_NODE_FACTORY_H
#define GENGODB_COMPILER_FRONTEND_SPARQL_NODE_FACTORY_H

#include "gengodb/compiler/frontend/sparql/generated/sparql_location.hh"

#include <memory>
#include <utility>

namespace gengodb::sparql::ast {

class NodeFactory {
   public:
   template <class T, class... Args>
   std::shared_ptr<T> node(const location& loc, Args&&... args) {
      auto result = std::make_shared<T>(std::forward<Args>(args)...);
      result->loc = loc;
      return result;
   }
};

} // namespace gengodb::sparql::ast

#endif // GENGODB_COMPILER_FRONTEND_SPARQL_NODE_FACTORY_H
