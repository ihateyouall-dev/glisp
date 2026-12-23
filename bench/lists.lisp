;;; lists.lisp - building and walking lists.
;;;
;;; Each recursive step passes the accumulated list. A list of numbers is shared
;;; with the callee, so the cost has to stay linear in the list length.

(defun build (n acc)
  (if (= n 0)
      acc
      (build (- n 1) (cons n acc))))

(set data (build 1500 nil))
(set doubled (map (lambda (x) (* x 2)) data))
(set evens (filter even? doubled))
(println (format "built {} elements, {} doubled, {} even" (len data) (len doubled) (len evens)))
(assert (= (len data) 1500))
(assert (= (car data) 1))
(assert (= (last data) 1500))
(assert (= (len evens) 1500))
