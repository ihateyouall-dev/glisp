;;; vm-calls.lisp - Recursive Fibonacci: exercises arithmetic and function calls.
;;;
;;; Run with and without --vm to compare the two execution paths:
;;;   time ./build/glisp bench/vm-calls.lisp
;;;   time ./build/glisp --vm bench/vm-calls.lisp

(defun fib (n)
  (if (< n 2)
      n
      (+ (fib (- n 1)) (fib (- n 2)))))

(set result (fib 25))
(println (format "fib(25) = {}" result))
(assert (= result 75025))
