;;; iter.lisp - Higher-order functions: map, filter, reduce, each, any?, all?

(defun to-list (coll)
  "Converts COLL to a list."
  (apply list coll))

(defun to-array (coll)
  "Converts COLL to a fixed array."
  (apply array coll))

(defun to-vector (coll)
  "Converts COLL to a dynamic vector."
  (apply vector coll))

(defun map (f coll)
  "Applies F to each element of COLL, preserving its collection type."
  ;; Dispatch on typeids: nil?, list?, vector? and friends are Lisp functions,
  ;; so each call would deep-copy COLL before the first element is even visited.
  (cond
    ((= (typeof coll) nil-t)
     nil)
    ((= (typeof coll) list-t)
     (let ((acc nil)
           (cur coll))
       (while (= (typeof cur) list-t)
         (set acc (cons (f (car cur)) acc))
         (set cur (cdr cur)))
       (if cur
           (assert nil "map: COLL must be a proper list"))
       (reverse acc)))
    ((= (typeof coll) vector-t)
     (let ((res {})
           (i 0)
           (n (len coll)))
       (while (< i n)
         (push res (f (get coll i)))
         (set i (+ i 1)))
       res))
    ((= (typeof coll) array-t)
     (let ((vec {})
           (i 0)
           (n (len coll)))
       (while (< i n)
         (push vec (f (get coll i)))
         (set i (+ i 1)))
       (apply array vec)))
    ((= (typeof coll) string-t)
     (let ((acc nil)
           (i 0)
           (n (len coll)))
       (while (< i n)
         (set acc (cons (f (get coll i)) acc))
         (set i (+ i 1)))
       (reverse acc)))
    (else (assert nil "map: COLL must be a list, array, vector, or string"))))

(defun filter (pred coll)
  "Keeps elements of COLL for which PRED is true, preserving its type."
  ;; Typeid dispatch avoids deep-copying COLL through the type predicates.
  (cond
    ((= (typeof coll) nil-t)
     nil)
    ((= (typeof coll) list-t)
     (let ((acc nil)
           (cur coll))
       (while (= (typeof cur) list-t)
         (if (pred (car cur))
             (set acc (cons (car cur) acc)))
         (set cur (cdr cur)))
       (if cur
           (assert nil "filter: COLL must be a proper list"))
       (reverse acc)))
    ((= (typeof coll) vector-t)
     (let ((res {})
           (i 0)
           (n (len coll)))
       (while (< i n)
         (let ((item (get coll i)))
           (if (pred item)
               (push res item)))
         (set i (+ i 1)))
       res))
    ((= (typeof coll) array-t)
     (let ((vec {})
           (i 0)
           (n (len coll)))
       (while (< i n)
         (let ((item (get coll i)))
           (if (pred item)
               (push vec item)))
         (set i (+ i 1)))
       (apply array vec)))
    ((= (typeof coll) string-t)
     (let ((res {})
           (i 0)
           (n (len coll)))
       (while (< i n)
         (let ((ch (get coll i)))
           (if (pred ch)
               (push res ch)))
         (set i (+ i 1)))
       (apply string-append res)))
    (else (assert nil "filter: COLL must be a list, array, vector, or string"))))

(defun reduce (f coll init)
  "Left fold of F over COLL starting from INIT."
  (if (= (typeof coll) list-t)
      (let ((acc init)
            (cur coll))
        (while (= (typeof cur) list-t)
          (set acc (f acc (car cur)))
          (set cur (cdr cur)))
        (if cur
            (assert nil "reduce: COLL must be a proper list"))
        acc)
      (let ((acc init)
            (i 0)
            (n (len coll)))
        (while (< i n)
          (set acc (f acc (get coll i)))
          (set i (+ i 1)))
        acc)))

(defun each (f coll)
  "Calls F for every element of COLL and returns nil."
  (if (= (typeof coll) list-t)
      (let ((cur coll))
        (while (= (typeof cur) list-t)
          (f (car cur))
          (set cur (cdr cur)))
        (if cur
            (assert nil "each: COLL must be a proper list")))
      (let ((i 0)
            (n (len coll)))
        (while (< i n)
          (f (get coll i))
          (set i (+ i 1))))))

(defun any? (pred coll)
  "Returns t when at least one element of COLL satisfies PRED."
  (if (= (typeof coll) list-t)
      (let ((cur coll)
            (found nil))
        ;; The test is written out: AND re-expands on every element, and NOT is
        ;; a Lisp call. Both would dominate a long list.
        (while (if found nil (= (typeof cur) list-t))
          (if (pred (car cur))
              (set found t))
          (set cur (cdr cur)))
        ;; A remainder means PRED matched early or the tail is improper. Only
        ;; the second case is an error: a proper list may stop before its end.
        (if cur
            (if (= (typeof cur) list-t)
                nil
                (assert nil "any?: COLL must be a proper list")))
        found)
      (let ((i 0)
            (n (len coll))
            (found nil))
        (while (if found nil (< i n))
          (if (pred (get coll i))
              (set found t))
          (set i (+ i 1)))
        found)))

(defun all? (pred coll)
  "Returns t when every element of COLL satisfies PRED."
  (if (= (typeof coll) list-t)
      (let ((cur coll)
            (failed nil))
        (while (if failed nil (= (typeof cur) list-t))
          (if (pred (car cur))
              nil
              (set failed t))
          (set cur (cdr cur)))
        ;; As in any?: an early failure leaves a proper remainder behind.
        (if cur
            (if (= (typeof cur) list-t)
                nil
                (assert nil "all?: COLL must be a proper list")))
        (not failed))
      (let ((i 0)
            (n (len coll))
            (failed nil))
        (while (if failed nil (< i n))
          (if (pred (get coll i))
              (set i (+ i 1))
              (set failed t)))
        (not failed))))

(defun sort-by (key coll)
  "Returns a sorted copy of COLL, ordered by (KEY element) in ascending order."
  (assert (function? key) "KEY must be function")
  (let ((i 0))
    (let ((decorated
           (map (lambda (x)
                  (let ((pos i))
                    (set i (+ i 1))
                    (cons (key x) (cons pos x))))
                coll)))
      (map (lambda (entry) (cdr (cdr entry))) (sort decorated)))))

(defun range (start end &optional step)
  "Returns a list of numbers from START up to but not including END, advancing by STEP."
  (assert (int? start) "START must be integer")
  (assert (int? end) "END must be integer")
  (let ((delta (if step step 1))
        (acc nil)
        (i start))
    (assert (int? delta) "STEP must be integer")
    (assert (not (= delta 0)) "STEP must be non-zero")
    (if (> delta 0)
        (while (< i end)
          (set acc (cons i acc))
          (set i (+ i delta)))
        (while (> i end)
          (set acc (cons i acc))
          (set i (+ i delta))))
    (reverse acc)))
