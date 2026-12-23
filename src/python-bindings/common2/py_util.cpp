#define CLASSAD2_MODULE_NAME  "classad2"
#define HTCONDOR2_MODULE_NAME "htcondor2"

PyObject_Handle *
get_handle_from(PyObject * py) {
	auto * py_handle = PyObject_GetAttrString( py, "_handle" );
	Py_DecRef(py_handle);
	return (PyObject_Handle *)py_handle;
}


//
// Because (at least) PyObject_CallObject() may raise an exception unrelated
// to the function being called (e.g., delayed signal handling can raise
// a `KeyboardInterrupt`), we need to propagate (arbitrary?) exceptions.
//
// To that end, we must either return NULL if and only if an exception has
// been set, or change the function signature.
//
// The object returned by this function owns the ClassAd passed into it; this
// functions deletes the ClassAd before returning NULL to deduplicate a bunch
// of code.
//
PyObject *
py_new_classad2_classad(ClassAd * classAd) {
	static PyObject * py_htcondor2_module = NULL;
	if( py_htcondor2_module == NULL ) {
		 py_htcondor2_module = PyImport_ImportModule( HTCONDOR2_MODULE_NAME );
	}

	static PyObject * py_htcondor2_classad_module = NULL;
	if( py_htcondor2_classad_module == NULL ) {
		py_htcondor2_classad_module = PyObject_GetAttrString( py_htcondor2_module, "classad" );
	}

	static PyObject * py_ClassAd_class = NULL;
	if( py_ClassAd_class == NULL ) {
		py_ClassAd_class = PyObject_GetAttrString( py_htcondor2_classad_module, "ClassAd" );
	}

	// The ClassAd constructor itself should only ever raise an exception
	// if given an invalid argument; NULL is a valid argument.  However,
	// any time we give control back to the Python interpreter, as we do
	// here, it can elect to do signal handling (instead), which may lead
	// to an exception.
	PyObject * pyClassAd = PyObject_CallObject(py_ClassAd_class, NULL);
	if( pyClassAd == NULL ) {
		delete classAd;

		// PyObject_CallObject() has already set an exception for us.
		return NULL;
	}

	auto * handle = get_handle_from(pyClassAd);

	// If we were given a C++ ClassAd object to create a Python ClassAd object
	// for, set handle->t appropriately.  We expect handle->t to be set (to
	// a heap-allocated empty ClassAd) by the Python ClassAd constructor; it
	// should never be NULL.
	if( classAd != NULL ) {
		// Arguably, for tracing purposes, we should call handle->f() here.
		if( handle->t != NULL ) { delete (ClassAd *)handle->t; }
		handle->t = (void *)classAd;
	}

	// _classad_init() correctly set handle->f already.
	return pyClassAd;
}


PyObject *
py_new_classad2_classad_via_copy(ClassAd * classAd) {
	// It is a programming error to pass this function a null pointer, so
	// blowing an assert would justified here.  However, if we _have_ made
	// such a mistake, it seems rather possible that it was the result of
	// an unexpected Python exception being raised.  If so, we don't want
	// to replace that exception with our own.  Otherwise, raising an
	// exception is probably our least user-hostile option.
	if( classAd == NULL ) {
		if( PyErr_Occurred() == NULL ) {
			// Using RuntimeError instead of HTCondorException to avoid
			// deciding how to deal with a global pointer that doesn't
			// exist in the classad2 module.
			PyErr_SetString( PyExc_RuntimeError, "Internal error: attempted to make a classad2.ClassAd from a NULL pointer" );
		}
		return NULL;
	}

	auto * c = classAd->Copy();
	if( c == NULL ) {
		// Presently, ClassAd::Copy() only fails if memory allocation fails.
		PyErr_SetString( PyExc_MemoryError, "ClassAd::Copy() failed" );
		return NULL;
	}

	// It is a programming error for this cast to fail, so blowing an assert
	// here would be justified.  That (should) also generate a C++ stack trace,
	// which might help us figure out what went wrong.  Conversely, that
	// removes the option for the script developer to try something else.  The
	// ideal option would probably be to generate the C++ stack trace but put
	// it in the Python exception to improve the bug report.
	ClassAd * copy = dynamic_cast<ClassAd *>(c);
	if( copy == NULL ) {
		// Using RuntimeError instead of HTCondorException to avoid
		// deciding how to deal with a global pointer that doesn't
		// exist in the classad2 module.
		PyErr_SetString( PyExc_RuntimeError, "Internal error: ClassAd::Copy() did not return a ClassAd *" );
		return NULL;
	}

	return py_new_classad2_classad(copy);
}


//
// Returns a new reference to a Python list of classad2.ClassAds, each a copy
// of the corresponding ad in `classAds`, which can be any range of ClassAd
// (e.g., std::vector<ClassAd>).  An empty range results in an empty list.
//
// Returns NULL if and only if a Python exception has been set.
//
template<typename ClassAdRange>
PyObject *
py_new_classad2_classad_list(ClassAdRange & classAds) {
	PyObject * list = PyList_New(0);
	if( list == NULL ) {
		// PyList_New() has already set an exception for us.
		return NULL;
	}

	for( auto & classAd : classAds ) {
		PyObject * pyClassAd = py_new_classad2_classad_via_copy(& classAd);
		if( pyClassAd == NULL ) {
			// py_new_classad2_classad_via_copy() has already set an exception for us.
			Py_DecRef(list);
			return NULL;
		}

		// PyList_Append() takes its own reference to pyClassAd.
		auto rv = PyList_Append(list, pyClassAd);
		Py_DecRef(pyClassAd);

		if( rv != 0 ) {
			// PyList_Append() has already set an exception for us.
			Py_DecRef(list);
			return NULL;
		}
	}

	return list;
}


PyObject *
py_new_datetime_datetime(long secs) {
	static PyObject * py_datetime_module = NULL;
	if( py_datetime_module == NULL ) {
		 py_datetime_module = PyImport_ImportModule( "datetime" );
	}

	static PyObject * py_datetime_class = NULL;
	if( py_datetime_class == NULL ) {
		py_datetime_class = PyObject_GetAttrString( py_datetime_module, "datetime" );
	}

	static PyObject * py_timezone_class = NULL;
	if( py_timezone_class == NULL ) {
		py_timezone_class = PyObject_GetAttrString( py_datetime_module, "timezone" );
	}

	static PyObject * py_timezone_utc = NULL;
	if( py_timezone_utc == NULL ) {
		py_timezone_utc = PyObject_GetAttrString( py_timezone_class, "utc" );
	}

	return PyObject_CallMethod(
	    py_datetime_class,
	    "fromtimestamp",
	    "OO",
	    PyLong_FromLong(secs),
	    py_timezone_utc
	);
}


PyObject *
py_new_classad_value( classad::Value::ValueType vt ) {
	static PyObject * py_classad2_module = NULL;
	if( py_classad2_module == NULL ) {
		py_classad2_module = PyImport_ImportModule( CLASSAD2_MODULE_NAME );
	}

	static PyObject * py_value_class = NULL;
	if( py_value_class == NULL ) {
		py_value_class = PyObject_GetAttrString( py_classad2_module, "Value" );
	}

	return PyObject_CallFunction(py_value_class, "l", vt);
}


//
// If we can't convert the ExprTree into a Python object and return that,
// make a deep copy of it, clear the parent scope, and return the
// ExprTree Python type with its _handle member set to the deep copy.
//
// If the API implies that the Python ExprTree can later be evaluated in
// the context of its (original) parent ad, then the Python ExprTree
// should have a member pointing to the `self` in this function.
//

PyObject *
py_new_classad_exprtree( ExprTree * original ) {
	static PyObject * py_classad2_module = NULL;
	if( py_classad2_module == NULL ) {
		 py_classad2_module = PyImport_ImportModule( CLASSAD2_MODULE_NAME );
	}

	static PyObject * py_exprtree_class = NULL;
	if( py_exprtree_class == NULL ) {
		py_exprtree_class = PyObject_GetAttrString( py_classad2_module, "ExprTree" );
	}

	static PyObject * py_exprtree_nill = NULL;
	if( py_exprtree_nill == NULL ) {
		py_exprtree_nill = PyObject_GetAttrString( py_exprtree_class, "_Nill" );
	}


	PyObject * pyArgsTuple = Py_BuildValue( "(O)", py_exprtree_nill );
	if( pyArgsTuple == NULL ) {
		// Py_BuildValue() has already set an exception for us.
		return NULL;
	}
	PyObject * pyExprTree = PyObject_CallObject(py_exprtree_class, pyArgsTuple );
	Py_DecRef(pyArgsTuple);

	if( pyExprTree == NULL ) {
		// PyObject_CallObject() has already set an exception for us.
		return NULL;
	}
	auto * handle = get_handle_from(pyExprTree);

	ExprTree * copy = original->Copy();
	copy->SetParentScope(NULL);

	// PyObject_CallObject() should have called __init__() for us, which
	// should call _exprtree_init(), which should have made sure that the
	// Python ClassAd object is valid by creating a new ExprTree for it.
	//
	// _exprtree_init() should have already set handle->f for us, as well.
	if( handle->t != NULL ) { delete (ClassAd *)handle->t; }

	handle->t = (void *)copy;
	handle->f = [](void *& v) { dprintf( D_PERF_TRACE, "[ExprTree]\n" ); delete (classad::ExprTree *)v; v = NULL; };
	return pyExprTree;
}


int
py_is_classad_exprtree(PyObject * py) {
	static PyObject * py_classad2_module = NULL;
	if( py_classad2_module == NULL ) {
		 py_classad2_module = PyImport_ImportModule( CLASSAD2_MODULE_NAME );
	}

	static PyObject * py_exprtree_class = NULL;
	if( py_exprtree_class == NULL ) {
		py_exprtree_class = PyObject_GetAttrString( py_classad2_module, "ExprTree" );
	}

	// The above should probably be factored out into its own function,
	// since it's identical in this one and in py_new_classad_exprtree.
	return PyObject_IsInstance( py, py_exprtree_class );
}


int
py_str_to_std_string(PyObject * py, std::string & str) {
	// TODO: once python 3.10 is the minimium version, we can use
	// PyUnicode_AsUTF8AndSize instead.

	PyObject * py_bytes = PyUnicode_AsUTF8String(py);
	if( py_bytes == NULL ) {
		// PyUnicode_AsUTF8String() has already set an exception for us.
		return -1;
	}

	char * buffer = NULL; // should treat this as a const char*, it is not a copy
	Py_ssize_t size = -1;
	if( PyBytes_AsStringAndSize(py_bytes, &buffer, &size) == -1 ) {
		// PyBytes_AsStringAndSize() has already set an exception for us.
		return -1;
	}

	str.assign( buffer, size );
	return 0;
}

int
py_str_to_utf8_and_size(PyObject * py, std::string_view & str) {
	// TODO: once python 3.10 is the minimium version, we can use
	// PyUnicode_AsUTF8AndSize instead.

	PyObject * py_bytes = PyUnicode_AsUTF8String(py);
	if( py_bytes == NULL ) {
		// PyUnicode_AsUTF8String() has already set an exception for us.
		return -1;
	}

	char* buffer;
	Py_ssize_t size;
	if( PyBytes_AsStringAndSize(py_bytes, &buffer, &size) == -1 ) {
		// PyBytes_AsStringAndSize() has already set an exception for us.
		return -1;
	}

	str = std::string_view(buffer, size);
	return 0;
}


int
py_is_classad_value(PyObject * py) {
	static PyObject * py_classad2_module = NULL;
	if( py_classad2_module == NULL ) {
		 py_classad2_module = PyImport_ImportModule( CLASSAD2_MODULE_NAME );
	}

	static PyObject * py_value_class = NULL;
	if( py_value_class == NULL ) {
		py_value_class = PyObject_GetAttrString( py_classad2_module, "Value" );
	}

	// The above should probably be factored out into its own function,
	// since it's identical in this one and in py_new_classad_exprtree.
	return PyObject_IsInstance( py, py_value_class );
}


int
py_is_datetime_datetime(PyObject * py) {
	static PyObject * py_module = NULL;
	if( py_module == NULL ) {
		 py_module = PyImport_ImportModule( "datetime" );
	}

	static PyObject * py_class = NULL;
	if( py_class == NULL ) {
		py_class = PyObject_GetAttrString( py_module, "datetime" );
	}

	// The above should probably be factored out into its own function,
	// since it's identical in this one and in py_new_datetime_datetime.
	return PyObject_IsInstance( py, py_class );
}


int
py_is_classad2_classad(PyObject * py) {
	static PyObject * py_classad2_module = NULL;
	if( py_classad2_module == NULL ) {
		py_classad2_module = PyImport_ImportModule( CLASSAD2_MODULE_NAME );
	}

	static PyObject * py_ClassAd_class = NULL;
	if( py_ClassAd_class == NULL ) {
		py_ClassAd_class = PyObject_GetAttrString( py_classad2_module, "ClassAd" );
	}

	// The above should probably be factored out into its own function,
	// since it's identical in this one and in py_new_classad2_classad
	return PyObject_IsInstance( py, py_ClassAd_class );
}


// This could probably be moved to htcondor2/submit.cpp.
PyObject *
py_new_htcondor2_submit_result( int clusterID, int procID, int num_procs, PyObject * pyClassAd, PyObject * pySpooledJobAds ) {
	static PyObject * py_htcondor2_module = NULL;
	if( py_htcondor2_module == NULL ) {
		 py_htcondor2_module = PyImport_ImportModule( HTCONDOR2_MODULE_NAME );
	}

	static PyObject * py_SubmitResult_class = NULL;
	if( py_SubmitResult_class == NULL ) {
		py_SubmitResult_class = PyObject_GetAttrString( py_htcondor2_module, "SubmitResult" );
	}

	return PyObject_CallFunction( py_SubmitResult_class,
	    "iiiOO", clusterID, procID, num_procs, pyClassAd, pySpooledJobAds
	);
}


PyObject *
py_new_htcondor2_spooled_proc_ad_list( std::vector< ClassAd * > * spooledProcAds ) {
	static PyObject * py_htcondor2_module = NULL;
	if( py_htcondor2_module == NULL ) {
		 py_htcondor2_module = PyImport_ImportModule( HTCONDOR2_MODULE_NAME );
	}

	static PyObject * py_SpooledProcAdList_class = NULL;
	if( py_SpooledProcAdList_class == NULL ) {
		py_SpooledProcAdList_class = PyObject_GetAttrString( py_htcondor2_module, "_SpooledProcAdList" );
	}

	PyObject * result = PyObject_CallFunction( py_SpooledProcAdList_class, NULL );
	auto * handle = get_handle_from(result);

	handle->t = (void *)spooledProcAds;
	handle->f = [](void *& v) { dprintf( D_PERF_TRACE, "[_SpooledProcAdList]\n" ); delete (std::vector<ClassAd *> *)v; v = NULL; };

	return result;
}


int
py_list_to_vector_of_strings( PyObject * l, std::vector<std::string> & v, const char * name ) {
    Py_ssize_t size = PyList_Size(l);
    for( int i = 0; i < size; ++i ) {
        PyObject * py_s = PyList_GetItem(l, i);
        if( py_s == NULL ) {
            // PyList_GetItem() has already set an exception for us.
            return -1;
        }

        if(! PyUnicode_Check(py_s)) {
            std::string exception;
            formatstr( exception, "%s must be a list of strings", name );
            PyErr_SetString(PyExc_TypeError, exception.c_str() );
            return -1;
        }

        std::string s;
        if( py_str_to_std_string(py_s, s) != -1 ) {
            v.push_back(s);
        } else {
            // py_str_to_std_str() has already set an exception for us.
            return -1;
        }
    }

    return 0;
}

int
py_list_to_projection( PyObject * l, classad::References & attrs, const char * name ) {
	Py_ssize_t size = PyList_Size(l);
	for( int i = 0; i < size; ++i ) {
		PyObject * py_s = PyList_GetItem(l, i);
		if( py_s == NULL ) {
			// PyList_GetItem() has already set an exception for us.
			return -1;
		}

		if(! PyUnicode_Check(py_s)) {
			std::string exception;
			formatstr( exception, "%s must be a list of strings", name );
			PyErr_SetString(PyExc_TypeError, exception.c_str() );
			return -1;
		}

		std::string_view str;
		if( py_str_to_utf8_and_size(py_s, str) != -1 ) {
			attrs.emplace(str);
		} else {
			// py_str_to_utf8_and_size() has already set an exception for us.
			return -1;
		}
	}

	return 0;
}


//
// Returns either NULL after having raised a Python exception, or a pointer
// to a PyList object containing-and-owning the classad2.ClassAds created
// from the vector of unique pointers to classad::ClassAds.
//
// On return, each unique_ptr in the vector will either be the original one,
// an empty one whose former pointer has been freed, or an empty one whose
// former pointer is now owned by the PyList object (via a Python ClassAd
// object).
//
// This allows the callers, if they pass a local vector, to just return this
// function call: either everything worked; or NULL is returned, an exception
// has been raised, and all of the C++ objects have been delete'd.
//

PyObject *
py_list_from_vector( std::vector<std::unique_ptr<ClassAd>> & adList, const char * where ) {
	PyObject * list = PyList_New(0);
	if( list == NULL ) {
		PyErr_SetString( PyExc_MemoryError, where );
		return NULL;
	}

	for( auto & classAd : adList ) {
		ClassAd * c = classAd.release();
		// `c` is now a loose, unowned pointer.  If it does not become
		// owned by something before going out of scope, it must be
		// delete()d.

		PyObject * pyClassAd = py_new_classad2_classad(c);
		if( pyClassAd == NULL ) {
			// At this point, every ClassAd originally in adList:
			//    (a) is owned by `adList`; or
			//    (b) was just deleted by py_new_classad2_classad(); or
			//    (b) is owned by `list`.
			//
			Py_DecRef(list);

			// py_new_classad2_classad() has already set an exception for us.
			return NULL;
		}
		auto rv = PyList_Append( list, pyClassAd );
		Py_DecRef(pyClassAd);

		if(rv != 0) {
			Py_DecRef(list);

			// PyList_Append() has already set an exception for us.
			return NULL;
		}
	}

	return list;
}
