;;; GC stress regression: marking must not recurse on the C stack for long
;;; cdr chains, deep car nesting, or long closure/environment chains, and
;;; everything reachable must survive forced collections.

;; Long proper list (cdr chain).
(set acc nil)
(set i 0)
(while (< i 100000)
  (set acc (cons i acc))
  (set i (1+ i)))
(pragma gc-collect)
(assert (= (len acc) 100000))
(assert (= (car acc) 99999))

;; Deep car nesting: (((...))).
(set nest nil)
(set i 0)
(while (< i 100000)
  (set nest (cons nest nil))
  (set i (1+ i)))
(pragma gc-collect)
(set depth 0)
(while nest
  (set nest (car nest))
  (set depth (1+ depth)))
(assert (= depth 100000))

;; Long closure chain: each closure's environment captures the previous one.
(defun wrap (f) (lambda (x) (f x)))
(set f (lambda (x) (* x 2)))
(set i 0)
(while (< i 50000)
  (set f (wrap f))
  (set i (1+ i)))
(pragma gc-collect)
(pragma gc-collect)

;; Allocation churn with periodic forced collections; kept data must survive.
(set keep nil)
(set i 0)
(while (< i 20000)
  (set tmp (list i (* i 2) [i i] {i}))
  (if (= (% i 100) 0) (set keep (cons tmp keep)))
  (if (= (% i 1000) 0) (pragma gc-collect))
  (set i (1+ i)))
(pragma gc-collect)
(assert (= (len keep) 200))
(assert (= (car (car keep)) 19900))
(assert (= (car acc) 99999))
(print "gc_stress ok")
