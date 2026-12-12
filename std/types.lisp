;;; types.lisp - Type predicates
;;;
;;; The predicates themselves (typeid?, instanceof?, int?, number?, string?,
;;; collection?, type=, ...) are native builtins registered in env.c, so calling
;;; one costs a single native call instead of a chain of Lisp helper calls.

(set null? nil?)
