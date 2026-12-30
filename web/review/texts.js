'use strict';

/*
 * The languages of the page. English is in the page and the server themselves;
 * for every other language there is a list here with the English as the key.
 * A word in {braces} stands for something that is put in, and stays as it is.
 *
 * To add a language, add it to LANGUAGES, TEXTS and BOOKS. Then run
 * tests/test_review_page_texts.py, which finds what is missing.
 */

const LANGUAGES = {en: 'English', es: 'Español'};

const TEXTS = {
  es: {
    // The top of the page, and signing in
    "Translation Review": "Revisión de la traducción",
    "Language": "Idioma",
    "Project": "Proyecto",
    "Users": "Usuarios",
    "Change password": "Cambiar la contraseña",
    "Sign out": "Cerrar sesión",
    "Name": "Nombre",
    "Password": "Contraseña",
    "Sign in": "Iniciar sesión",
    "If you have forgotten your password, ask an administrator for a new link.": "Si olvidó su contraseña, pida un enlace nuevo a un administrador.",
    "Choose a password": "Elija una contraseña",
    "Old password": "Contraseña anterior",
    "New password": "Contraseña nueva",
    "Show the password": "Mostrar la contraseña",
    "It needs at least 8 characters. You sign in with this name and password from now on.": "Debe tener al menos 8 caracteres. De ahora en adelante, inicie sesión con este nombre y esta contraseña.",
    "Save password": "Guardar la contraseña",
    "Cancel": "Cancelar",
    "Your password is saved.": "Su contraseña está guardada.",

    // The users
    "Back to the review": "Volver a la revisión",
    "Name of a new user": "Nombre del usuario nuevo",
    "Somebody who also reviews in Verdad needs the same name here as there.": "Quien también revisa en Verdad necesita el mismo nombre aquí que allá.",
    "Add user": "Agregar usuario",
    "administrator": "administrador",
    "reviewer": "revisor",
    "no password yet": "todavía sin contraseña",
    "last here {date}": "última visita: {date}",
    "never here": "nunca ha entrado",
    "you": "usted",
    "New link": "Enlace nuevo",
    "Make a link for {name} to choose a new password? An earlier link stops working.": "¿Crear un enlace para que {name} elija una contraseña nueva? El enlace anterior deja de funcionar.",
    "Make reviewer": "Hacer revisor",
    "Should {name} no longer manage users and make final decisions?": "¿Quitar a {name} el permiso de administrar usuarios y tomar decisiones finales?",
    "Make administrator": "Hacer administrador",
    "Should {name} be able to manage users and make final decisions?": "¿Permitir a {name} administrar usuarios y tomar decisiones finales?",
    "Remove": "Quitar",
    "Remove {name}? They can't sign in any more. What they decided stays.": "¿Quitar a {name}? Ya no podrá iniciar sesión. Lo que decidió se conserva.",
    "Link": "Enlace",
    "Send this link to {name}. It opens the page where they choose their password. It works once, within 30 days, and is shown only now.": "Envíe este enlace a {name}. Abre la página donde se elige la contraseña. Funciona una sola vez, dentro de 30 días, y solo se muestra ahora.",
    "The link is copied.": "El enlace está copiado.",
    "Copy link": "Copiar el enlace",

    // The chapter
    "Book": "Libro",
    "Book {number}": "Libro {number}",
    "Chapter": "Capítulo",
    "Next for me": "Mi siguiente",
    "{approved} of {all} verses approved, {waiting} waiting for you": "{approved} de {all} versículos aprobados, {waiting} pendientes para usted",
    "Nothing else is waiting for you. Thank you!": "No le queda nada por revisar. ¡Gracias!",
    "There is nothing to review yet.": "Todavía no hay nada que revisar.",
    "Meanings of the words: {terms}": "Significados de las palabras: {terms}",

    // The state of a verse
    "no draft": "sin borrador",
    "the source has changed": "el texto original cambió",
    "to review": "por revisar",
    "to settle": "por resolver",
    "needs a new draft": "necesita otro borrador",
    "needs a second review": "necesita otra revisión",
    "approved": "aprobado",
    "{given} of {needed} approvals": "{given} de {needed} aprobaciones",
    "There is no draft yet. You can write the verse here.": "Todavía no hay borrador. Puede escribir el versículo aquí.",
    "The source text was corrected after this verse was approved. Compare them, and approve the verse again.": "El texto original se corrigió después de aprobar este versículo. Compárelos y vuelva a aprobar el versículo.",
    "The reviewers chose different wordings, or a question was answered and the person who asked hasn't agreed yet. Approve the wording that should stay.": "Los revisores eligieron redacciones distintas, o se respondió una pregunta y quien la hizo todavía no está de acuerdo. Apruebe la redacción que debe quedar.",
    "This verse waits for a new draft. You can also write it here.": "Este versículo espera otro borrador. También puede escribirlo aquí.",
    "This verse waits for the reviews of {missing} other people.": "Este versículo espera la revisión de otras {missing} personas.",
    "This verse waits for another person's review.": "Este versículo espera la revisión de otra persona.",
    "Somebody asks for your opinion about this verse.": "Alguien pide su opinión sobre este versículo.",
    "{given} people have reviewed this verse already. To get your own opinion, their decisions are shown only after yours.": "{given} personas ya revisaron este versículo. Para que usted dé su propia opinión, las decisiones de ellas se muestran solo después de la suya.",
    "Somebody has reviewed this verse already. To get your own opinion, their decision is shown only after yours.": "Alguien ya revisó este versículo. Para que usted dé su propia opinión, la decisión de esa persona se muestra solo después de la suya.",

    // One verse
    "Greek, word by word": "Griego, palabra por palabra",
    "Hebrew, word by word": "Hebreo, palabra por palabra",
    "Wordings": "Redacciones",
    "Draft by": "Borrador de",
    "By": "De",
    "rejected": "rechazado",
    "Accepted by": "Aceptado por",
    "Use": "Usar",
    "In use": "En uso",
    "Replace what you wrote?": "¿Reemplazar lo que escribió?",
    "Notes": "Notas",
    "asks for another look": "pide otra revisión",
    "rejected a draft": "rechazó un borrador",
    "comments": "comenta",
    "made a final decision": "tomó una decisión final",
    "decided": "decidió",
    "Your wording": "Su redacción",
    "Wording": "Redacción",
    "Note": "Nota",
    "A note for the others and for the next draft": "Una nota para los demás y para el próximo borrador",
    "Meaning": "Significado",
    "Grammar": "Gramática",
    "Word choice": "Elección de palabras",
    "Style": "Estilo",
    "Not as in the source": "No es como el original",

    // Decisions
    "Approve": "Aprobar",
    "Ask somebody": "Preguntar a alguien",
    "Reject this draft": "Rechazar este borrador",
    "Save note only": "Guardar solo la nota",
    "Final decision": "Decisión final",
    "Verse {verse}: your decision is saved.": "Versículo {verse}: su decisión está guardada.",
    "Verse {verse}: somebody else will look at it.": "Versículo {verse}: otra persona lo revisará.",
    "Verse {verse}: the wording is rejected.": "Versículo {verse}: la redacción está rechazada.",
    "Verse {verse}: your note is saved.": "Versículo {verse}: su nota está guardada.",
    "Verse {verse}: your final decision is saved.": "Versículo {verse}: su decisión final está guardada.",
    "Approve this wording in place of what everybody decided about this verse?": "¿Aprobar esta redacción en lugar de lo que decidieron todos sobre este versículo?",
    "Write the reason for the final decision in the note first.": "Primero escriba en la nota la razón de la decisión final.",

    // What Verdad found in a draft (src/project/DraftText.cpp)
    "Unexpected characters: {characters}": "Caracteres inesperados: {characters}",
    "Part of the text is still in English": "Una parte del texto todavía está en inglés",
    "Very short; something may be left out": "Muy corto; puede faltar algo",
    "Very long; something may be added": "Muy largo; puede sobrar algo",
    "The model is unsure of: {words}": "El modelo no está seguro de: {words}",

    // Problems
    "There is no connection. What you wrote is kept on this device.": "No hay conexión. Lo que escribió se conserva en este dispositivo.",
    "The firewall of the web server refused this. If there are quotation marks or semicolons in your note, try it without them.": "El cortafuegos del servidor web rechazó esto. Si hay comillas o puntos y comas en su nota, pruebe sin ellos.",
    "The server didn't answer properly. Try again.": "El servidor no respondió bien. Inténtelo de nuevo.",

    // What the server answers (api.php and rules.php)
    "Something went wrong on the server. Try again later.": "Algo salió mal en el servidor. Inténtelo más tarde.",
    "The request can't be read.": "No se puede leer la solicitud.",
    "This text is too long or can't be read.": "Este texto es demasiado largo o no se puede leer.",
    "This project isn't on the server.": "Este proyecto no está en el servidor.",
    "Only an administrator can do this.": "Solo un administrador puede hacer esto.",
    "This name can't be used.": "No se puede usar este nombre.",
    "Please sign in.": "Inicie sesión, por favor.",
    "There were too many wrong passwords. Try again in 15 minutes.": "Hubo demasiadas contraseñas equivocadas. Inténtelo de nuevo en 15 minutos.",
    "This name and password don't belong together.": "El nombre y la contraseña no coinciden.",
    "This link was used already or is too old. If you have chosen a password, sign in with it. Otherwise ask for a new link.": "Este enlace ya se usó o es demasiado antiguo. Si ya eligió una contraseña, inicie sesión con ella. Si no, pida un enlace nuevo.",
    "The password must have at least 8 characters, and not more than about 72.": "La contraseña debe tener al menos 8 caracteres y no más de unos 72.",
    "The old password isn't right.": "La contraseña anterior no es correcta.",
    "There is a user with the name {name} already.": "Ya hay un usuario con el nombre {name}.",
    "There is no user with the name {name}.": "No hay ningún usuario con el nombre {name}.",
    "Another administrator has to do this for you.": "Otro administrador tiene que hacer esto por usted.",
    "This chapter isn't here yet.": "Este capítulo todavía no está aquí.",
    "This verse isn't here yet.": "Este versículo todavía no está aquí.",
    "This request comes from another site.": "Esta solicitud viene de otro sitio.",
    "This wording isn't there any more. Load the page again.": "Esta redacción ya no existe. Vuelva a cargar la página.",
    "Write the comment first.": "Primero escriba el comentario.",
    "There is no wording yet. Write one first.": "Todavía no hay redacción. Primero escriba una.",
    "Give a reason for the final decision in the note.": "Dé en la nota una razón para la decisión final.",
    "Write your question in the note first.": "Primero escriba su pregunta en la nota.",
    "Write in the note what is wrong with it first.": "Primero escriba en la nota qué tiene de malo."
  },
};

/** The names of the 66 books, where they aren't the project's own English ones. */
const BOOKS = {
  es: ['Génesis', 'Éxodo', 'Levítico', 'Números', 'Deuteronomio', 'Josué', 'Jueces', 'Rut',
       '1 Samuel', '2 Samuel', '1 Reyes', '2 Reyes', '1 Crónicas', '2 Crónicas', 'Esdras',
       'Nehemías', 'Ester', 'Job', 'Salmos', 'Proverbios', 'Eclesiastés', 'Cantares', 'Isaías',
       'Jeremías', 'Lamentaciones', 'Ezequiel', 'Daniel', 'Oseas', 'Joel', 'Amós', 'Abdías',
       'Jonás', 'Miqueas', 'Nahúm', 'Habacuc', 'Sofonías', 'Hageo', 'Zacarías', 'Malaquías',
       'Mateo', 'Marcos', 'Lucas', 'Juan', 'Hechos', 'Romanos', '1 Corintios', '2 Corintios',
       'Gálatas', 'Efesios', 'Filipenses', 'Colosenses', '1 Tesalonicenses',
       '2 Tesalonicenses', '1 Timoteo', '2 Timoteo', 'Tito', 'Filemón', 'Hebreos', 'Santiago',
       '1 Pedro', '2 Pedro', '1 Juan', '2 Juan', '3 Juan', 'Judas', 'Apocalipsis'],
};

let language = 'en';

/** The language that was chosen on this device, or the first the browser asks for. */
function firstLanguage() {
  let chosen = null;
  try {
    chosen = localStorage.getItem('verdad:language');
  } catch { /* A private window may not allow it. */ }
  return [chosen, ...navigator.languages.map(one => one.split('-')[0])]
    .find(one => Object.keys(LANGUAGES).includes(one)) ?? 'en';
}

/** A text with something in the place of each word in braces. */
const filled = (text, values) => text.replace(/\{(\w+)\}/g, (all, name) => values[name] ?? all);

/** A text of the page in its language. */
const t = (text, values = {}) => filled(TEXTS[language]?.[text] ?? text, values);

/**
 * The same for a finished message in English, from the server or from Verdad.
 * One that isn't known stays as it is.
 */
function translated(message) {
  const texts = TEXTS[language] ?? {};
  if (texts[message]) return texts[message];
  for (const [english, text] of Object.entries(texts)) {
    const [before, name, after] = english.split(/\{(\w+)\}/);
    if (before && name && message.length > before.length + after.length &&
        message.startsWith(before) && message.endsWith(after)) {
      return filled(text, {[name]: message.slice(before.length, message.length - after.length)});
    }
  }
  return message;
}
