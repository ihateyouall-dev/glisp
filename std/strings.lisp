;;; strings.lisp - String searching and splitting helpers

(defun string-index (haystack needle)
  "Returns the index of the first occurrence of NEEDLE in HAYSTACK, or nil."
  (assert (string? haystack) "HAYSTACK must be string")
  (assert (string? needle) "NEEDLE must be string")
  (cond
    ((= (len needle) 0) 0)
    (else
     (let ((n (len haystack))
           (m (len needle))
           (i 0)
           (found nil))
       (while (and (<= (+ i m) n) (nil? found))
         (if (= (substring haystack i (+ i m)) needle)
             (set found i))
         (set i (+ i 1)))
       found))))

(defun string-contains? (haystack needle)
  "Returns t when NEEDLE occurs in HAYSTACK, otherwise nil."
  (assert (string? haystack) "HAYSTACK must be string")
  (assert (string? needle) "NEEDLE must be string")
  (not (nil? (string-index haystack needle))))

(defun string-split (string separator)
  "Returns a list of the pieces of STRING between SEPARATOR occurrences."
  (assert (string? string) "STRING must be string")
  (assert (string? separator) "SEPARATOR must be string")
  (assert (> (len separator) 0) "SEPARATOR must be non-empty")
  (let ((n (len string))
        (m (len separator))
        (start 0)
        (i 0)
        (parts nil))
    (while (<= (+ i m) n)
      (cond
        ((= (substring string i (+ i m)) separator)
         (set parts (cons (substring string start i) parts))
         (set i (+ i m))
         (set start i))
        (else
         (set i (+ i 1)))))
    (reverse (cons (substring string start n) parts))))

(defun string-join (list separator)
  "Returns the elements of LIST converted to strings and joined with SEPARATOR."
  (assert (or (list? list) (nil? list)) "LIST must be list")
  (assert (string? separator) "SEPARATOR must be string")
  ;; Collect the pieces and append once: growing a single string with
  ;; string-append reallocates the whole result on every element.
  (let ((pieces nil)
        (cur list)
        (started nil))
    (while cur
      (if started
          (set pieces (cons (to-string (car cur)) (cons separator pieces)))
          (set pieces (cons (to-string (car cur)) pieces)))
      (set started t)
      (set cur (cdr cur)))
    (apply string-append (reverse pieces))))

(defun string-starts-with? (string prefix)
  "Returns t when STRING begins with PREFIX."
  (assert (string? string) "STRING must be string")
  (assert (string? prefix) "PREFIX must be string")
  (let ((n (len string))
        (m (len prefix)))
    (if (> m n)
        nil
        (= (substring string 0 m) prefix))))

(defun string-ends-with? (string suffix)
  "Returns t when STRING ends with SUFFIX."
  (assert (string? string) "STRING must be string")
  (assert (string? suffix) "SUFFIX must be string")
  (let ((n (len string))
        (m (len suffix)))
    (if (> m n)
        nil
        (= (substring string (- n m) n) suffix))))

(defun string-repeat (string count)
  "Returns STRING repeated COUNT times; a count of zero or less gives an empty string."
  (assert (string? string) "STRING must be string")
  (assert (int? count) "COUNT must be integer")
  ;; Doubling: appending one copy per iteration reallocates the whole result
  ;; every time, which is quadratic in COUNT.
  (let ((acc "")
        (block string)
        (remaining count))
    (while (> remaining 0)
      (if (= (% remaining 2) 1)
          (set acc (string-append acc block)))
      (set remaining (/ remaining 2))
      (if (> remaining 0)
          (set block (string-append block block))))
    acc))

(defun string-replace (string from to)
  "Returns STRING with every occurrence of FROM replaced by TO."
  (assert (string? string) "STRING must be string")
  (assert (string? from) "FROM must be string")
  (assert (string? to) "TO must be string")
  (assert (> (len from) 0) "FROM must be non-empty")
  ;; Splitting first avoids re-slicing the remainder on every occurrence.
  (string-join (string-split string from) to))

(defun string-whitespace? (string)
  "Returns t when STRING is one space, tab or newline character."
  (assert (string? string) "STRING must be string")
  (or (= string " ") (= string "\t") (= string "\n") (= string "\r")))

(defun string-trim-left (string)
  "Returns STRING without leading whitespace."
  (assert (string? string) "STRING must be string")
  (let ((n (len string))
        (i 0))
    (while (and (< i n) (string-whitespace? (get string i)))
      (set i (+ i 1)))
    (substring string i n)))

(defun string-trim-right (string)
  "Returns STRING without trailing whitespace."
  (assert (string? string) "STRING must be string")
  (let ((i (len string)))
    (while (and (> i 0) (string-whitespace? (get string (- i 1))))
      (set i (- i 1)))
    (substring string 0 i)))

(defun string-trim (string)
  "Returns STRING without leading or trailing whitespace."
  (string-trim-right (string-trim-left string)))

(defun format (template &rest args)
  "Returns TEMPLATE with each {} replaced by the next argument converted with to-string."
  (assert (string? template) "TEMPLATE must be string")
  ;; Scan the template by index instead of reslicing its tail on every
  ;; placeholder: substring copies the rest of the unit, so reslicing made the
  ;; whole call quadratic in the template length.
  (let* ((n (len template))
         (pieces nil)
         (remaining args)
         (start 0)
         (i 0))
    (while (< i (- n 1))
      (if (and (= (get template i) "{") (= (get template (+ i 1)) "}"))
          (progn
            ;; Testing REMAINING directly avoids copying the argument list.
            (assert remaining "Not enough arguments for format")
            (set pieces (cons (to-string (car remaining))
                              (cons (substring template start i) pieces)))
            (set remaining (cdr remaining))
            (set i (+ i 2))
            (set start i))
          (set i (+ i 1))))
    (apply string-append (reverse (cons (substring template start n) pieces)))))

(defun string-pad-left (string width)
  "Returns STRING right-aligned in WIDTH characters, padded with spaces on the left."
  (assert (string? string) "STRING must be string")
  (assert (int? width) "WIDTH must be integer")
  (let ((gap (- width (len string))))
    (string-append (if (> gap 0) (string-repeat " " gap) "") string)))

(defun string-pad-right (string width)
  "Returns STRING left-aligned in WIDTH characters, padded with spaces on the right."
  (assert (string? string) "STRING must be string")
  (assert (int? width) "WIDTH must be integer")
  (let ((gap (- width (len string))))
    (string-append string (if (> gap 0) (string-repeat " " gap) ""))))

(defun string-lines (text)
  "Returns the lines of TEXT, splitting on newlines and dropping a trailing carriage return."
  (assert (string? text) "TEXT must be string")
  (if (= (len text) 0)
      nil
      (let ((parts (string-split (string-replace text "\r\n" "\n") "\n"))
            (rev nil))
        (while parts
          (set rev (cons (car parts) rev))
          (set parts (cdr parts)))
        (if (and (not (nil? (cdr rev))) (= (car rev) ""))
            (reverse (cdr rev))
            (reverse rev)))))
