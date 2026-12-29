;;; vm_smoke.lisp - Smoke coverage for the bytecode VM.

(defun add2 (x)
  "Returns X plus 2."
  (+ x 2))
(assert (= (add2 40) 42))

(defun choose (x)
  (if (> x 0) 1 2))
(assert (= (choose 3) 1))
(assert (= (choose -1) 2))

(defun locals ()
  (let ((a 1) (b 2))
    (+ a b)))
(assert (= (locals) 3))

(defun loop-to-5 ()
  (let ((i 0))
    (while (< i 5)
      (set i (+ i 1)))
    i))
(assert (= (loop-to-5) 5))

(defmacro vm-when (c b)
  (cons (quote if) (cons c (cons b nil))))
(defun guarded (x)
  (vm-when (> x 0) x))
(assert (= (guarded 4) 4))

(defun make-adder (n)
  (lambda (x) (+ x n)))
(assert (= ((make-adder 10) 5) 15))

(defun rest-len (&rest xs)
  (len xs))
(assert (= (rest-len 1 2 3) 3))

(set-global vm-counter 0)
(defun bump ()
  (set-global vm-counter (+ vm-counter 1)))
(bump)
(assert (= vm-counter 1))

(defun nest-fib (n)
  (if (< n 2) n (+ (nest-fib (- n 1)) (nest-fib (- n 2)))))
(assert (= (nest-fib 15) 610))

(defun nest-even (n) (if (= n 0) t (nest-odd (- n 1))))
(defun nest-odd (n) (if (= n 0) nil (nest-even (- n 1))))
(assert (nest-even 1000))

(defun nest-keep (a b)
  (let ((c (+ a b)))
    (+ c (nest-fib 5) a b)))
(assert (= (nest-keep 1 2) 11))

(pragma gc-collect)
(assert (= (add2 1) 3))

(println "vm_smoke ok")
