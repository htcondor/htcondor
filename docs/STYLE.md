# HTCONDOR Style guide

## Tone and voice

TBD (To be documented)

## Adding Examples

When adding examples it is good practice to add a link that points back the the examples source for users to
reference. Given our documentation can change or break links please use stable links described in [Stable Links](STABLE-LINKS.md)
so that we can easily move example code locations without old copies being broken.

### IP addresses in examples

Never use real IP addresses in examples or sample output. Use only addresses that are reserved for documentation:

| **Type** | **Use**                                                | **Reserved by** |
|:---------|:-------------------------------------------------------|:----------------|
| IPv4     | `192.0.2.0/24`, `198.51.100.0/24`, or `203.0.113.0/24` | RFC 5737        |
| IPv6     | `2001:db8::/32`                                        | RFC 3849        |

When an example needs more than one network, such as a private network and a public one, use a different IPv4 range for each.
Remember to replace addresses inside of sinful strings as well (i.e. `<192.0.2.43:9618?addrs=192.0.2.43-9618>`).

### Hostnames in examples

Use made up hostnames rather than the names of real machines. Base them on the domains that are reserved for documentation
by RFC 2606, where each domain has a meaning and is paired with an IPv4 range:

| **Domain**    | **Represents**                         | **IPv4 range**    |
|:--------------|:---------------------------------------|:------------------|
| `example.com` | The local pool                         | `192.0.2.0/24`    |
| `example.org` | A partner institution or a second pool | `198.51.100.0/24` |
| `example.net` | Everything else outside of the pool    | `203.0.113.0/24`  |

Avoid `example.edu` because it is not reserved by RFC 2606.

Suggested hostnames:

| **Hostname**                                           | **Use for**                                               |
|:-------------------------------------------------------|:----------------------------------------------------------|
| `cm.example.com`                                       | Central manager                                           |
| `cm1.example.com`, `cm2.example.com`                   | High availability central managers                        |
| `ap1.example.com`, `ap2.example.com`                   | Access Points (use `ap2` for a remote one)                |
| `ep1.example.com`, `ep2.example.com`                   | Execution Points (i.e. `slot1@ep1.example.com`)           |
| `gpu-ep1.example.com`                                  | Execution Point with GPUs or other special hardware       |
| `ce1.example.com`                                      | HTCondor-CE or other grid entry point                     |
| `ccb.example.com`                                      | Connection broker separate from the central manager       |
| `data.example.com`                                     | File transfer URLs and web or object storage              |
| `login.example.com`                                    | SSH or login node                                         |
| `laptop.example.com`                                   | A user's own machine (i.e. for remote job submission)     |
| `cm.example.org`, `ap1.example.org`, `ep1.example.org` | Hosts in a second pool (i.e. for flocking)                |
| `untrusted.example.net`                                | A host to deny in security examples                       |

Number Access Points and Execution Points even when an example has only one, so that adding a second does not require
renaming the first. Other names are fine when none of these fit. Keep the real names of services that readers need to
use, such as `htcondor.org` or `github.com`.

Try to keep the pairing of hostname and IP address consistent across the documentation: a host should have the same address
everywhere in an example, and preferably the same one that other pages use for it. This is a best effort goal, so check for
an existing pairing to reuse (i.e. `grep -rn ap1.example.com docs`), but do not spend a lot of time on it or rewrite
unrelated examples just to make them match.

## Syntax and markup

The current manual, in Sphinx format, with some custom extensions, has been automatically converted from LaTeX sources,
and as such, there are some remaining inconsistencies in the formatting.  We are currently converting the manual to this
new consistent form as a long term background task, but please use this new syntax when adding new documentation and
cleaning up old.  In general, we are replacing all explicit formatting commands (like bold or italic) with semantically
meaningful commands, like **:subcom:** or **:macro:**

### Built in sphinx markups

Sphinx comes equipped with some useful pre-built roles (extentions) and directives usable in our documentation to
automatically html formating and stylizing. A full list of [roles](https://www.sphinx-doc.org/en/master/usage/restructuredtext/roles.html)
and [directives](https://www.sphinx-doc.org/en/master/usage/restructuredtext/directives.html) can be found in the sphinx
documentation. Some notable ones are listed below:

- Code Block -- **.. code-block::\<language\>**
    - Note: There are custom inline code block references that use our custom language formats.
      See [section on custom inline code blocks](#Custom-Inline-Code-Blocks)
- Warning -- **.. warning::**
- Note -- **.. note::**
- Sidebar -- **.. sidebar::**
- Mermaid graph -- **.. mermaid::**
- Sphinx Tabs -- **.. tabs::** (See [sphinx-tabs](https://sphinx-tabs.readthedocs.io/en/latest/))

### HTCondor specific markups

**.. hidden::** is a directive to hide sections/portions away in the official ReadTheDocs build while
still displaying for local builds. This is useful to add documentation for a feature that is not intended
to be released for a couple versions or to add long winded comments in the docs. Use **.. hidden:: X.Y.Z**
to specify an intended release version that the documentation should be in the official documentation. If
the specified version is less than or equal to the current version a warning is printed at build time. You
can also use the **:comment:** tag to mark the section as a comment that is never shown (even locally).

Hidden sections can contain section headings, using the same underline styles as the rest of the page. Anything after the
hidden section is part of the last heading inside of it, so only use headings when the hidden section is immediately followed
by another heading (or is at the end of the page).

Examples:

Hidden section:
```
.. hidden::

    This won't build in the ReadTheDocs but will locally!
```

Targeted hidden version:
```
.. hidden:: 24.5.1

    This will do as above but output a warning at build time
    if the current release version become 24.5.1 or greater.
```

Long winded comment:
```
.. hidden::
    :comment:

    This will always be hidden (even in the locally built docs)
    because it is a comment!
```

---

**.. faux-definition::** and **.. fake-definition::** are custom directives to allow nice looking
multi-term definition lists. By default RST allows the following format to create a terminology to
definition list:

```
Term 1
    Definition

Term 2
    Definition

Term 3
    Definition
```

However, to make nice looking HTML pages that show multiple terminology items associated with a single
definition as multiple lines you can do the following:

```
Term 1-A
    .. faux-definition::

Term 1-B
    Definition

Term 2
    Definition

Term 3
    Definition
```

---

**.. include-history::** is a directive to help create release version histories where entries are
stored in a single place to reduce the amount of copying of an entry between multiple releases. This
also automates the process of having all version history entries that are propagated upwards to feature
to easily be flattened in one history rather than stating all entries from X.Y.Z are also included. This
directive requires the type of entry it is including (**bugs**/**features**) and can additionally take
multiple versions (X.Y.Z) to get history entries from.

When provided versions to include, the directive will check for a file in the **version-history** sub-directory
called **v\<Major\>-version.hist** (i.e. 24.3.1 -> **version-history/v24-version.hist**). This file contains
normal RST list elements as version history entries associated to a specific version and entry type specified
prior to the entries by the banner line: '**\*\*\* version type**' (i.e. '**\*\*\* 24.3.1 bugs**').

Example static history entry file **v24-version.hist**:
```
*** 24.3.1 bugs

- Version history 1
  :jira:`1111`

- Version history 2
  :jira:`2222`

*** 24.3.1 features

- Version history 3
  :jira:`3333`
  :jira:`4444`

** 24.0.3 bugs

- Version history 4
  :jira:`5555`
```

To include comments in this file either start a line with **#** or **//** such as follows:
```
*** 24.6.1 features

# This is a comment
// This is also a comment
- Version history blah blah blah
  :jira`1234`
```

The **include-history** directive can take additional content to parse into the entries list along with those
that are parsed from the static history entry files. The **:exclude:** tag can be used with a comment separated
list of jira ticket numbers to use as a filter to not add associated history entries to the resulting list. Finally,
if not associated version history entries are found and no additional content is provided, then the directive
will return **- None.**.

Examples:

Include bugs and features from v24.3.1
```
.. include-history:: bugs 24.3.1

.. include-history:: features 24.3.1
```

Include bugs from multiple versions:
```
.. include-history:: bugs 24.3.1 24.0.3
```

Exclude specific version history for ticket #2222:
```
.. include-history:: bugs 24.3.1
    :exclude: 2222
```

Exclude a version history with multiple attributed tickets:
```
.. include-history:: features 24.3.1
    :exclude: 3333,4444
```

Include history entry with additional content:
```
.. include-history:: features 24.3.1

    - Extra version history
      :jira:`6666`
```

---

**:jira:** is used to automatically create links to one or more JIRA tickets and create a version history
anchor for easy linking. Multiple comma separated ticket numbers can be provided.

Example: **:jira:\`1234\`** -- Link to one JIRA Ticket (#1234)

Example: **:jira:\`1234,9876\`** -- Make links to two JIRA tickets (#1234 and #9876)

---

**:hist-anchor:** is used to add a version history entry anchor for entries with no associated **:jira:**
tag. The provided contents can either be the keyword *default* (case insensitive) or a valid URL string.
Note: Spaces are automatically replaced with hyphens.

Example: **:hist-anchor:\`default\`** -- Create default anchor for entry (*version-history*)

Example: **:hist-anchor:\`Release Notes\`** -- Create *Release-Notes* anchor for version history entry.

---

**:index:** used to add entries to the index.  Our users do rely on the index, so take care to make good entries.  It
is encouraged to have multiple meaningful index entries for the same topic. In some cases it may make sense
to have both an index and inverted index entry for a topic.  For example, we have a primary index entry
for every classad function, and also an inverted entry, with one top-level entry for "classad functions", with
a subentry for each function under that. The form of the command is

Example:  **:index:\`executable name\<single; executable name; and checkpointing\>\`** -- This 
makes a main index entry named `executable`, with
an indented link under it named `and checkpointing`.  Multiple
descriptions/usage for a single index entry make it easy for readers to find
related items that may be located in different places in the manual.

---

**:config-template:** is used in the configuration introduction page to define an anchor for a designated
configuration template, and to automatically create an index entry. This is used for both templated categories
and full templates. When specifying a full template (not a category), this role needs to specify the associated
category in **\<\>**. Defined templates and template categories can then be referenced by the **:macro:** role
(see below).

Example: **:config-template:\`POLICY\`** -- Defines anchor and indexes the POLICY category.

Example: **:config-template:\`Desktop\<POLICY\>\`** -- Defines anchor and indexes the Desktop policy configuration template.

Example: **:config-template:\`Monitor( Args )\<FEATURE\>\`** -- Defines anchor and indexes the Monitor feature
configuration template, but displays **Monitor( Args )** in documentation.

---

**:macro-def:** is used in the configuration macros reference page to define an anchor for the above to target,
and an index entry. If given an argument, the index pairing will be the name of the macro and
**[Arg] Configuration Options**. Any macros without an additional argument will just be paired with
**Configuration Options**.

Example: **:macro-def:\`START\`**

Example: **:macro-def:\`START[Startd]\`**

If the **:macro-def:** is being added to a file other than one listed below, be sure to update **macro.py**
extension to know where to find the newly added macro definition (i.e. add the file path).

|          **Macro Definition Files**         |
|:-------------------------------------------:|
|    admin-manual/configuration-macros        |
|    cloud-computing/annex-configuration      |

---

**:macro:** used to reference a condor config macro knob declared with **macro-def** as above. **macro** creates
a reference (link) from the existing position to the entry in the configuration macros page. If given an argument,
it will also create and index entry with a subheading under the macro name.

Example: **:macro:\`START\`**

Example: **:macro:\`START[with Preemption]\`**

The **:macro:** role can also be used to reference configuration templates and template categories when provided
**use Category:Template** or **use Category**.

Example: **:macro:\`use POLICY\`** -- Creates reference to the configuration template POLICY category.

Example: **:macro:\`use Feature:Monitor\`** -- Creates a reference to the Monitor feature configuration template.

Example: **:macro:\`use ROLE:Personal[setting up a mini-condor]\`** -- Creates a reference to the personal role
configuration template and creates and index entry labeled **setting up a mini-condor**.

---

**:subcom-def:** is used in the condor_submit manual page to define a condor submit command.  **:subcom-def:** 
takes one argument, the name of the submit command. It creates an index entry
and an anchor for the following command to use.  It should only be used in the condor submit manual page.

Example:  **:subcom-def:\`environment\`** 

---

**:subcom:** references a condor submit command that has been **subcom-def**'d as above.  **subcom** creates
a reference (link) from the existing position to the entry in the submit manual.  If given an argument, it will
also create an index entry with a subheading under the main one.

Example:  **:subcom:\`environment\`** -- makes a reference from here to the condor_submit man page

Example:  **:subcom:\`environment[container universe]\`** -- does the above plus add index entry under *environment*

---

**:tool:** is used to make a reference link to an HTCondor command line tools manual page in the
documentation. If given optional information in brackets, it will also create an index option
under the tools name.

Example: **:tool:\`condor_q\`** -- makes a reference from here to the condor\_q manual page.

Example: **:tool:\`condor_q[using Autoformatting]\`** -- does the above plus makes an index entry under condor\_q.

Example: **:tool:\`htcondor job status\`** -- will make a reference link as *htcondor job status* that links to the htcondor tool man page.

---

**:docman:** creates a cross-reference to another HTCondor manual page that works correctly for both HTML and man-page builds. In an HTML build it emits a **:doc:** link to the target page; in a man-page build it emits a **:manpage:** reference with the correct section number. The man page section defaults to `1` if not specified. An explicit display title can be given with the standard Sphinx `title <target>` syntax.

Example: **:docman:\`condor_submit\`** -- links to the condor_submit HTML page or renders as `condor_submit(1)` in a man page.

Example: **:docman:\`htcondor-jdl(1)\`** -- links to the htcondor-jdl HTML page or renders as `htcondor-jdl(1)` in a man page.

Example: **:docman:\`the JDL reference \<htcondor-jdl(1)\>\`** -- uses "the JDL reference" as the display title in HTML and renders as `htcondor-jdl(1)` in a man page.

Links to other parts of the manual can also be made. Those pages are not part of man-page builds, so a man page displays only the title (in italics). Use these in man pages instead of **:doc:** and **:ref:**, which cause *unknown document* and *undefined label* warnings in man-page builds. Always give a title, and start the path with `/`.

Example: **:docman:\`Print Format Tables \</classads/print-formats\>\`** -- links to a page.

Example: **:docman:\`Multi-Line Values \</admin-manual/introduction-to-configuration:multi-line values\>\`** -- links to a section of a page, given by the title of the section. If a page has more than one section with that title, add a label and link to that instead.

Example: **:docman:\`dataflow jobs \<ref:dataflow\>\`** -- links to an explicit label (i.e. `.. _dataflow:`).

Example: **:docman:\`condor_submit \</man-pages/condor_submit\>\`** -- links to a man page from outside of the `man-pages` directory. Still renders as `condor_submit(1)` in a man page.

---

**:ad-attr:** references ClassAd attributes to the that have been defined by **:classad-attribute-def:**. **:ad-attr:**
creates a reference (link) from the existing position to the appropriate ClassAd Type documentation page. This extension
can be given addition details via *key=value* information separated by semi-colons in brackets.

Extra **:ad-attr:** detail keywords:
- **Index** -- Creates an index entry with the value name under the attribute
- **Type** -- Specifies file to link to based on explicit ClassAd type. See Option to file mapping below

|    **Type**    |               **File**               |
|:---------------|:------------------------------------:|
| ACCOUNTING     | accounting-classad-attributes        |
| ADDED_COLLECTOR| classad-attributes-added-by-collector|
| COLLECTOR      | collector-classad-attributes         |
| DAEMONCORE     | daemon-core-statistics-attributes    |
| DEFRAG         | defrag-classad-attributes            |
| GRID           | grid-classad-attributes              |
| JOB            | job-classad-attributes               |
| MACHINE        | machine-classad-attributes           |
| MASTER         | daemon-master-classad-attributes     |
| NEGOTIATOR     | negotiator-classad-attributes        |
| SCHEDD         | scheduler-classad-attributes         |
| SUBMITTER      | submitter-classad-attributes         |

Note: This extension will properly handle references to ClassAd attributes that are specified with the following scope:

1. **My.**
2. **Target.**

Example: **:ad-attr:**\`DAGManJobId\` -- Makes a reference link for *Job ClassAd Attributes*

Example: **:ad-attr**\`DAGManJobId[index="within Node Job"]` -- does as above plus makes an index entry under *DAGManJobId*

Example: **:ad-attr:**\`Machine[type=Master]\` -- Makes reference for *Machine* attribute to correct documentation page (daemon-master-classad-attributes)

Example: **:ad-attr:**\`Machine[type=Master;index="on EPs"]\` -- does as above plus makes an index entry under *Machine*

Example: **:ad-attr:**\`Target.HasFileTransfer\` -- Makes reference to *HasFileTransfer* while displaying *Target.HasFileTransfer*

---

**:dag-cmd-def:** is used in the DAGMan Quick Reference section to automatically create a page anchor and
index entry for the provided DAG command. All DAG commands defined this way will be indexed under the
**DAG Commands** section.

Example: **:dag-cmd-def:\`JOB\`** -- Defines anchor and index for the **JOB** command.

---

**:dag-cmd:** is used inline to create a reference link to the specified DAG commands definition. If provided extra
information via **[Text]** then this role will automatically produce an index entry with the provided text.

Example: **:dag-cmd:\`SUBDAG\`** -- Creates a reference to the **SUBDAG** command definition.

Example: **:dag-cmd:\`SUBDAG[DAG-ception]\`** -- Does as above while also creating the index entry **DAG-ception**.

---

**:classad-function-def:** is used in the ClassAd Builtin Functions section to automatically create a page anchor and
index entry for ClassAd Functions. All ClassAd Functions defined this way will have an index entry (**FunctionName()**)
produced under **ClassAd Functions**. **Note:** All defined functions expect a **ReturnType** and parenthesis' **()**.
Arguments are optional and will not break the extension.

Example: **:classad-function-def:\`Boolean foo()\`** -- Creates an anchor and index for **foo()**

Example: **:classad-function-def:\`String listMembers(list [, filter])\`** -- Creates an anchor and index for **listMembers()**

---

**:classad-function:** is used inline to create a reference link to the specified ClassAd Function definition. If
provided extra information via **[Text]** then this role will automatically produce an index entry with the provided
text. **Note:** The function name may or may not contain parenthesis' **()**.

Example: **:classad-function:\`foo\`** -- Creates a reference to the **foo()** function definition.

Example: **:classad-function:\`foo()\`** -- Creates a reference to the **foo()** function definition.

Example: **:classad-function:\`foo()[Custom Index]\`** -- Does as above while also creating the index entry **Custom Index**.


### Custom Inline Code Blocks
 
The following sphinx roles have been defined to allow easy inline code blocks using
our custom language highlighting.

1. **:classad:** | A single *key = value* line in a ClassAd | Example: **:classad:\`foo = bar\`**
2. **:ad-expr:** | A ClassAd expression (i.e. *value*) | Example: **:ad-expr:\`MAX({1024, (TransferInputSizeMB+1) * 1.25}) * 1024\`**
3. **:config:**  | A single configuration line | Example: **:config:\`CONDOR_HOST = remote.pool.host\`**
4. **:jdl:**     | A single line from the Job Description Language (JDL) | Example: **:jdl:\`exectuable = /bin/sleep\`**
5. **:dag:**     | A single line from the DAG Description Language | Example: **:dag:\`JOB FOO job.sub\`**
