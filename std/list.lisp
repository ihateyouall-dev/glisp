;;; list.lisp - List accessors and operations

(defun list (&rest args)
  "Returns ARGS as a list. Collection arguments are copied, because a call binds
copies; array, vector and cons share their arguments."
  args)

(defun first (x)
  "Returns the first element of X."
  (car x))

(defun last (x)
  "Returns the last element of X. Linear in the list length."
  (if (nil? x)
      nil
      (nth x (1- (len x)))))

(defun last-pair (lst)
  "Returns the last cons cell of LST. An improper list is allowed: its final
cell is the last pair, and the atom in its cdr is left in place."
  (assert (= (typeof lst) list-t) "LST must be a non-empty list")
  (let ((cur lst))
    (while (= (typeof (cdr cur)) list-t)
      (set cur (cdr cur)))
    cur))

(defun nthcdr (lst count)
  "Returns LST after skipping its first COUNT elements, sharing the remaining
cells; a COUNT past the end gives nil."
  (assert (int? count) "COUNT must be integer")
  (drop lst count))

(defun list-tail (lst count)
  "Returns the sublist of LST after its first COUNT elements, sharing the
remaining cells; a COUNT past the end gives nil."
  (assert (int? count) "COUNT must be integer")
  (drop lst count))

(defun list-ref (lst index)
  "Returns the element of LST at INDEX; a negative or too large INDEX is an
error, as is an improper list that ends before INDEX."
  (assert (int? index) "INDEX must be integer")
  (nth lst index))

(defun caar (x)
  (car (car x)))

(defun cadr (x)
  (car (cdr x)))

(defun cdar (x)
  (cdr (car x)))

(defun cddr (x)
  (cdr (cdr x)))

(defun caddr (x)
  (car (cdr (cdr x))))

(defun reverse (lst)
  "Returns a new list with the elements of LST in reverse order."
  (let ((acc nil))
    (while lst
      (set acc (cons (car lst) acc))
      (set lst (cdr lst)))
    acc))

(defun append (a b)
  "Returns the concatenation of lists A and B."
  (let ((rev (reverse a))
        (acc b))
    (while rev
      (set acc (cons (car rev) acc))
      (set rev (cdr rev)))
    acc))

(defun member (item lst)
  "Returns the sublist starting at ITEM, or nil when ITEM is absent."
  (let ((cur lst)
        (found nil))
    ;; The condition is walked directly: wrapping it in AND runs a macro
    ;; expansion on every element.
    (while cur
      (if (= (car cur) item)
          (progn
            (set found cur)
            (set cur nil))
          (set cur (cdr cur))))
    found))

(defun remove (item lst)
  "Returns a new list holding the elements of LST that are not = to ITEM.
The comparison is the same one MEMBER uses; use FILTER for a predicate."
  (let ((acc nil)
        (cur lst))
    (while (= (typeof cur) list-t)
      (if (= (car cur) item)
          nil
          (set acc (cons (car cur) acc)))
      (set cur (cdr cur)))
    (if cur
        (assert nil "remove: LST must be a proper list"))
    (reverse acc)))

(defun delete (item lst)
  "Returns a new list holding the elements of LST that are not = to ITEM.
GLisp calls receive copies of their collection arguments, so a destructive
variant would not reach the caller's list; DELETE is therefore the same as
REMOVE."
  (remove item lst))

(defun count (item lst)
  "Returns how many elements of LST are = to ITEM, using MEMBER's comparison."
  (let ((total 0)
        (cur lst))
    (while (= (typeof cur) list-t)
      (if (= (car cur) item)
          (set total (+ total 1)))
      (set cur (cdr cur)))
    (if cur
        (assert nil "count: LST must be a proper list"))
    total))

(defun sum (lst)
  "Returns the sum of the numbers in LST; an empty list sums to 0."
  (let ((total 0)
        (cur lst))
    (while (= (typeof cur) list-t)
      (set total (+ total (car cur)))
      (set cur (cdr cur)))
    (if cur
        (assert nil "sum: LST must be a proper list"))
    total))

(defun take-while (pred lst)
  "Returns the longest prefix of LST whose elements satisfy PRED."
  (assert (function? pred) "PRED must be function")
  (let ((acc nil)
        (cur lst))
    ;; The loop stops on the first element PRED rejects, so the remainder is
    ;; never visited; an improper tail is still an error when it is reached.
    (while (if (= (typeof cur) list-t) (pred (car cur)) nil)
      (set acc (cons (car cur) acc))
      (set cur (cdr cur)))
    (if (and cur (not (= (typeof cur) list-t)))
        (assert nil "take-while: LST must be a proper list"))
    (reverse acc)))

(defun drop-while (pred lst)
  "Returns LST without the longest prefix whose elements satisfy PRED."
  (assert (function? pred) "PRED must be function")
  (let ((cur lst))
    (while (if (= (typeof cur) list-t) (pred (car cur)) nil)
      (set cur (cdr cur)))
    (if (and cur (not (= (typeof cur) list-t)))
        (assert nil "drop-while: LST must be a proper list"))
    cur))

(defun take (lst count)
  "Returns the first COUNT elements of LST as a new list."
  (assert (int? count) "COUNT must be integer")
  (let ((acc nil)
        (cur lst)
        (i 0))
    ;; The loop tests one value at a time: AND expands to a fresh decision tree
    ;; on every element, while CUR itself is the cheapest emptiness test.
    (while (< i count)
      (if cur
          (progn
            (set acc (cons (car cur) acc))
            (set cur (cdr cur))
            (set i (+ i 1)))
          (set i count)))
    (reverse acc)))

(defun drop (lst count)
  "Returns LST without its first COUNT elements, sharing the remaining cells."
  (assert (int? count) "COUNT must be integer")
  (let ((cur lst)
        (i 0))
    (while (< i count)
      (if cur
          (progn
            (set cur (cdr cur))
            (set i (+ i 1)))
          (set i count)))
    cur))

(defun zip (a b)
  "Returns a list of two-element lists from A and B, stopping at the shorter one."
  (let ((acc nil))
    (if (= (typeof a) list-t)
        (let ((cur a))
          (while (= (typeof cur) list-t)
            (set cur (cdr cur)))
          (if cur
              (assert nil "zip: arguments must be proper lists"))))
    (if (= (typeof b) list-t)
        (let ((cur b))
          (while (= (typeof cur) list-t)
            (set cur (cdr cur)))
          (if cur
              (assert nil "zip: arguments must be proper lists"))))
    (cond
      ((and (or (= (typeof a) nil-t) (= (typeof a) list-t))
            (or (= (typeof b) nil-t) (= (typeof b) list-t)))
       (while a
         (if b
             (progn
               (set acc (cons (list (car a) (car b)) acc))
               (set a (cdr a))
               (set b (cdr b)))
             (set a nil)))
       (if (or (and a (not (= (typeof a) list-t)))
               (and b (not (= (typeof b) list-t))))
           (assert nil "zip: arguments must be proper lists")))
      ((= (typeof a) list-t)
       ;; Walk a list directly so mixing a list with an indexed collection stays
       ;; linear instead of calling nth on every successive list position.
       (let ((n (len b))
             (i 0))
         (while (< i n)
           (if a
               (progn
                 (set acc (cons (list (car a) (nth b i)) acc))
                 (set a (cdr a))
                 (set i (+ i 1)))
               (set i n)))
         (if (and a (not (= (typeof a) list-t)))
             (assert nil "zip: arguments must be proper lists"))))
      ((= (typeof b) list-t)
       ;; Walk a list directly so mixing a list with an indexed collection stays
       ;; linear instead of calling nth on every successive list position.
       (let ((n (len a))
             (i 0))
         (while (< i n)
           (if b
               (progn
                 (set acc (cons (list (nth a i) (car b)) acc))
                 (set b (cdr b))
                 (set i (+ i 1)))
               (set i n)))
         (if (and b (not (= (typeof b) list-t)))
             (assert nil "zip: arguments must be proper lists"))))
      (else
       ;; Arrays and vectors are walked by index.
       (let ((n (if (< (len a) (len b)) (len a) (len b)))
             (i 0))
         (while (< i n)
           (set acc (cons (list (nth a i) (nth b i)) acc))
           (set i (+ i 1))))))
    (reverse acc)))

(defun flatten (x)
  "Returns a flat list of the atoms in X, descending into nested lists."
  (let ((acc nil)
        (pending (cons x nil)))
    ;; nil is the empty list here, so (flatten nil) is nil, not (nil).
    (while pending
      (let ((cur (car pending)))
        (set pending (cdr pending))
        ;; Walk down the cars, queueing each cdr as a frame to visit later.
        ;; Every cons cell is entered exactly once, so the walk is linear in
        ;; the number of cells rather than quadratic in the nesting depth.
        (while (= (typeof cur) list-t)
          (set pending (cons (cdr cur) pending))
          (set cur (car cur)))
        ;; nil contributes no atom; an improper tail is an atom like any other.
        (if cur
            (set acc (cons cur acc)))))
    (reverse acc)))

(defun assoc (key alist)
  "Returns the first pair in ALIST whose car is KEY, or nil when there is none."
  (let ((cur alist)
        (found nil))
    ;; Entries that are not cons cells (nil, atoms) are skipped, as in Emacs.
    (while cur
      (if found
          (set cur nil)
          (progn
            (let ((e (car cur)))
              (if (= (typeof e) list-t)
                  (if (= (car e) key)
                      (set found e))))
            (set cur (cdr cur)))))
    found))

(defun alist-get (key alist &optional default)
  "Returns the value paired with KEY in ALIST, or DEFAULT when KEY is absent."
  (let ((pair (assoc key alist)))
    (if (nil? pair)
        default
        (cdr pair))))

(defun alist-delete (key alist)
  "Returns ALIST without the pairs whose car is KEY."
  (let ((acc nil)
        (cur alist))
    (while cur
      ;; Non-pair entries are kept unchanged instead of crashing on car.
      (let ((e (car cur)))
        (if (= (typeof e) list-t)
            (if (= (car e) key)
                nil
                (set acc (cons e acc)))
            (set acc (cons e acc))))
      (set cur (cdr cur)))
    (reverse acc)))
