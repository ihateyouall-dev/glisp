;;; argv_test.lisp - Script arguments and the end-of-options marker.

(assert (= (len *argv*) 2))
(assert (string? (car *argv*)))
(assert (= (car *argv*) "first"))
(assert (string? (car (cdr *argv*))))
(assert (= (car (cdr *argv*)) "-v"))
(println "argv ok")
