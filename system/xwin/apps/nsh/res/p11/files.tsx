import { mount } from "nsh";
import { Window } from "nsh/desktop";
import { Documents } from "./documents";

import { explorer } from "./explorer";

function App() { return <Documents kind="files" explorer={explorer}/>; }
mount(()=><Window id="main" renderer="nsh-xwin">{App}</Window>);
