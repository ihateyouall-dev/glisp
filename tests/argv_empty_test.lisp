;;; argv_empty_test.lisp - A script without arguments sees nil.

(assert (nil? *argv*))
(println "argv empty ok")
